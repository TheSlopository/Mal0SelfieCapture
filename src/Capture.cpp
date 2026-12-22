#include "Capture.h"

#include "Paths.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <d3d11.h>
#include <dxgi.h>
#include <objbase.h>
#include <wincodec.h>

#include <DirectXPackedVector.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <system_error>

namespace Capture
{
	namespace
	{
		using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);

		constexpr std::size_t kPresentSlot = 8;  // IUnknown (3) + IDXGIObject (4) + IDXGIDeviceSubObject (1)

		PresentFn     g_originalPresent = nullptr;
		FrameCallback g_onFrame = nullptr;

		std::mutex          g_lock;
		bool                g_wanted = false;
		Image               g_image;
		std::atomic<Result> g_result{ Result::kNone };

		template <class T>
		struct Ref
		{
			T* p = nullptr;
			~Ref()
			{
				if (p) {
					p->Release();
				}
			}
			T** operator&() { return &p; }
			T*  operator->() const { return p; }
			explicit operator bool() const { return p != nullptr; }
		};

		// COM for WIC on whatever thread calls in (the game's threads usually have it already).
		struct ComScope
		{
			HRESULT hr;
			ComScope() :
				hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED))
			{}
			~ComScope()
			{
				if (hr == S_OK || hr == S_FALSE) {
					CoUninitialize();
				}
			}
		};

		// One row of the back buffer into B, G, R, 255.
		bool ConvertRow(DXGI_FORMAT a_format, const std::uint8_t* a_src, std::uint8_t* a_dst, std::uint32_t a_width)
		{
			switch (a_format) {
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
			case DXGI_FORMAT_R8G8B8A8_TYPELESS:
				for (std::uint32_t x = 0; x < a_width; ++x) {
					a_dst[x * 4 + 0] = a_src[x * 4 + 2];
					a_dst[x * 4 + 1] = a_src[x * 4 + 1];
					a_dst[x * 4 + 2] = a_src[x * 4 + 0];
					a_dst[x * 4 + 3] = 255;
				}
				return true;
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
			case DXGI_FORMAT_B8G8R8A8_TYPELESS:
			case DXGI_FORMAT_B8G8R8X8_UNORM:
			case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
				for (std::uint32_t x = 0; x < a_width; ++x) {
					std::memcpy(a_dst + x * 4, a_src + x * 4, 3);
					a_dst[x * 4 + 3] = 255;
				}
				return true;
			case DXGI_FORMAT_R10G10B10A2_UNORM:
			case DXGI_FORMAT_R10G10B10A2_TYPELESS:
				for (std::uint32_t x = 0; x < a_width; ++x) {
					std::uint32_t v;
					std::memcpy(&v, a_src + x * 4, 4);
					a_dst[x * 4 + 0] = static_cast<std::uint8_t>(((v >> 20) & 0x3FF) >> 2);
					a_dst[x * 4 + 1] = static_cast<std::uint8_t>(((v >> 10) & 0x3FF) >> 2);
					a_dst[x * 4 + 2] = static_cast<std::uint8_t>((v & 0x3FF) >> 2);
					a_dst[x * 4 + 3] = 255;
				}
				return true;
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
				for (std::uint32_t x = 0; x < a_width; ++x) {
					std::uint16_t h[4];
					std::memcpy(h, a_src + x * 8, 8);
					for (int c = 0; c < 3; ++c) {
						const float f = std::clamp(DirectX::PackedVector::XMConvertHalfToFloat(h[c]), 0.0f, 1.0f);
						a_dst[x * 4 + (2 - c)] = static_cast<std::uint8_t>(f * 255.0f + 0.5f);
					}
					a_dst[x * 4 + 3] = 255;
				}
				return true;
			default:
				return false;
			}
		}

		bool Grab(IDXGISwapChain* a_swapChain, Image& a_out)
		{
			Ref<ID3D11Texture2D>     backBuffer;
			Ref<ID3D11Device>        device;
			Ref<ID3D11DeviceContext> context;

			HRESULT hr = a_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer));
			if (FAILED(hr) || !backBuffer) {
				spdlog::error("capture: the swap chain gave no back buffer ({:08X})", static_cast<std::uint32_t>(hr));
				return false;
			}
			backBuffer->GetDevice(&device);
			if (!device) {
				spdlog::error("capture: no device");
				return false;
			}
			device->GetImmediateContext(&context);

			D3D11_TEXTURE2D_DESC desc{};
			backBuffer->GetDesc(&desc);

			ID3D11Texture2D*     source = backBuffer.p;
			Ref<ID3D11Texture2D> resolved;
			if (desc.SampleDesc.Count > 1) {
				D3D11_TEXTURE2D_DESC rd = desc;
				rd.SampleDesc = { 1, 0 };
				rd.Usage = D3D11_USAGE_DEFAULT;
				rd.BindFlags = 0;
				rd.CPUAccessFlags = 0;
				rd.MiscFlags = 0;
				if (FAILED(device->CreateTexture2D(&rd, nullptr, &resolved))) {
					spdlog::error("capture: could not resolve the multisampled back buffer");
					return false;
				}
				context->ResolveSubresource(resolved.p, 0, backBuffer.p, 0, desc.Format);
				source = resolved.p;
			}

			D3D11_TEXTURE2D_DESC sd = desc;
			sd.SampleDesc = { 1, 0 };
			sd.Usage = D3D11_USAGE_STAGING;
			sd.BindFlags = 0;
			sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			sd.MiscFlags = 0;
			sd.MipLevels = 1;
			sd.ArraySize = 1;
			Ref<ID3D11Texture2D> staging;
			hr = device->CreateTexture2D(&sd, nullptr, &staging);
			if (FAILED(hr)) {
				spdlog::error("capture: no staging texture ({:08X}, format {})", static_cast<std::uint32_t>(hr), static_cast<int>(desc.Format));
				return false;
			}
			context->CopyResource(staging.p, source);

			D3D11_MAPPED_SUBRESOURCE mapped{};
			hr = context->Map(staging.p, 0, D3D11_MAP_READ, 0, &mapped);
			if (FAILED(hr)) {
				spdlog::error("capture: the picture could not be read back ({:08X})", static_cast<std::uint32_t>(hr));
				return false;
			}

			a_out.width = desc.Width;
			a_out.height = desc.Height;
			a_out.bgra.assign(static_cast<std::size_t>(desc.Width) * desc.Height * 4, 0);
			bool ok = true;
			for (std::uint32_t y = 0; y < desc.Height && ok; ++y) {
				ok = ConvertRow(desc.Format, static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
					a_out.bgra.data() + static_cast<std::size_t>(y) * desc.Width * 4, desc.Width);
			}
			context->Unmap(staging.p, 0);

			if (!ok) {
				spdlog::error("capture: back buffer format {} is not one this plugin reads", static_cast<int>(desc.Format));
				a_out = {};
				return false;
			}
			spdlog::info("capture: {} x {} (format {}) copied", desc.Width, desc.Height, static_cast<int>(desc.Format));
			return true;
		}

		HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* a_swapChain, UINT a_syncInterval, UINT a_flags)
		{
			if (!(a_flags & DXGI_PRESENT_TEST)) {
				bool wanted = false;
				{
					std::scoped_lock lock(g_lock);
					wanted = std::exchange(g_wanted, false);
				}
				if (wanted) {
					Image image;
					const bool ok = Grab(a_swapChain, image);
					{
						std::scoped_lock lock(g_lock);
						g_image = std::move(image);
					}
					g_result = ok ? Result::kOk : Result::kFailed;
				}
				if (g_onFrame) {
					g_onFrame();
				}
			}
			return g_originalPresent(a_swapChain, a_syncInterval, a_flags);
		}

		Ref<IWICImagingFactory> Factory()
		{
			Ref<IWICImagingFactory> factory;
			const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory.p));
			if (FAILED(hr)) {
				spdlog::error("WIC is not available ({:08X})", static_cast<std::uint32_t>(hr));
			}
			return factory;
		}

		void MakeFolder(const std::filesystem::path& a_file)
		{
			std::error_code ec;
			std::filesystem::create_directories(a_file.parent_path(), ec);
		}
	}

	bool Install(void* a_swapChain, FrameCallback a_onFrame)
	{
		if (!a_swapChain) {
			spdlog::error("capture: the game has no swap chain yet");
			return false;
		}
		if (g_originalPresent) {
			return true;
		}

		g_onFrame = a_onFrame;
		auto** vtable = *reinterpret_cast<void***>(a_swapChain);

		DWORD oldProtect = 0;
		if (!VirtualProtect(&vtable[kPresentSlot], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect)) {
			spdlog::error("capture: could not unprotect the swap chain's table ({})", GetLastError());
			return false;
		}
		g_originalPresent = reinterpret_cast<PresentFn>(vtable[kPresentSlot]);
		vtable[kPresentSlot] = reinterpret_cast<void*>(&HookedPresent);
		VirtualProtect(&vtable[kPresentSlot], sizeof(void*), oldProtect, &oldProtect);

		spdlog::info("capture: Present hooked (swap chain {}, original {})", a_swapChain, reinterpret_cast<void*>(g_originalPresent));
		return true;
	}

	void Request()
	{
		std::scoped_lock lock(g_lock);
		g_wanted = true;
		g_image = {};
		g_result = Result::kPending;
	}

	Result Poll()
	{
		auto r = g_result.load();
		if (r == Result::kOk || r == Result::kFailed) {
			g_result = Result::kNone;
		}
		return r;
	}

	Image TakeImage()
	{
		std::scoped_lock lock(g_lock);
		return std::move(g_image);
	}

	Image Tilt(const Image& a_image, float a_degrees)
	{
		if (a_image.empty() || std::abs(a_degrees) < 0.05f) {
			return a_image;
		}
		const float w = static_cast<float>(a_image.width);
		const float h = static_cast<float>(a_image.height);
		const float t = a_degrees * 0.01745329f;
		const float c = std::cos(t);
		const float s = std::sin(t);
		// zoom so the turned frame still covers the whole picture (no empty corners)
		const float zoom = std::abs(c) + std::max(w / h, h / w) * std::abs(s);

		Image out;
		out.width = a_image.width;
		out.height = a_image.height;
		out.bgra.assign(a_image.bgra.size(), 255);

		const float cx = (w - 1) * 0.5f;
		const float cy = (h - 1) * 0.5f;
		const auto  at = [&](int x, int y, int ch) {
            x = std::clamp(x, 0, static_cast<int>(a_image.width) - 1);
            y = std::clamp(y, 0, static_cast<int>(a_image.height) - 1);
            return static_cast<float>(a_image.bgra[(static_cast<std::size_t>(y) * a_image.width + x) * 4 + ch]);
		};
		for (std::uint32_t y = 0; y < out.height; ++y) {
			for (std::uint32_t x = 0; x < out.width; ++x) {
				// output pixel -> source pixel: undo the turn (screen y points down)
				const float dx = (static_cast<float>(x) - cx) / zoom;
				const float dy = (static_cast<float>(y) - cy) / zoom;
				const float sx = cx + dx * c + dy * s;
				const float sy = cy - dx * s + dy * c;
				const int   x0 = static_cast<int>(std::floor(sx));
				const int   y0 = static_cast<int>(std::floor(sy));
				const float fx = sx - x0;
				const float fy = sy - y0;
				auto*       dst = &out.bgra[(static_cast<std::size_t>(y) * out.width + x) * 4];
				for (int ch = 0; ch < 3; ++ch) {
					const float top = at(x0, y0, ch) * (1 - fx) + at(x0 + 1, y0, ch) * fx;
					const float bottom = at(x0, y0 + 1, ch) * (1 - fx) + at(x0 + 1, y0 + 1, ch) * fx;
					dst[ch] = static_cast<std::uint8_t>(std::clamp(top * (1 - fy) + bottom * fy + 0.5f, 0.0f, 255.0f));
				}
			}
		}
		return out;
	}

	Image Resize(const Image& a_image, std::uint32_t a_width, std::uint32_t a_height)
	{
		Image out;
		if (a_image.empty()) {
			return out;
		}
		ComScope com;
		auto     factory = Factory();
		if (!factory) {
			return out;
		}
		Ref<IWICBitmap>       bitmap;
		Ref<IWICBitmapScaler> scaler;
		if (FAILED(factory->CreateBitmapFromMemory(a_image.width, a_image.height, GUID_WICPixelFormat32bppBGRA, a_image.width * 4,
				static_cast<UINT>(a_image.bgra.size()), const_cast<BYTE*>(a_image.bgra.data()), &bitmap)) ||
			FAILED(factory->CreateBitmapScaler(&scaler)) ||
			FAILED(scaler->Initialize(bitmap.p, a_width, a_height, WICBitmapInterpolationModeFant))) {
			spdlog::error("resize to {} x {} failed", a_width, a_height);
			return out;
		}
		out.width = a_width;
		out.height = a_height;
		out.bgra.resize(static_cast<std::size_t>(a_width) * a_height * 4);
		if (FAILED(scaler->CopyPixels(nullptr, a_width * 4, static_cast<UINT>(out.bgra.size()), out.bgra.data()))) {
			spdlog::error("resize to {} x {} failed (copy)", a_width, a_height);
			return {};
		}
		return out;
	}

	bool SavePng(const Image& a_image, const std::filesystem::path& a_file)
	{
		if (a_image.empty()) {
			return false;
		}
		ComScope com;
		auto     factory = Factory();
		if (!factory) {
			return false;
		}
		MakeFolder(a_file);

		Ref<IWICStream>            stream;
		Ref<IWICBitmapEncoder>     encoder;
		Ref<IWICBitmapFrameEncode> frame;
		HRESULT                    hr = factory->CreateStream(&stream);
		if (SUCCEEDED(hr)) {
			hr = stream->InitializeFromFilename(a_file.c_str(), GENERIC_WRITE);
		}
		if (SUCCEEDED(hr)) {
			hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
		}
		if (SUCCEEDED(hr)) {
			hr = encoder->Initialize(stream.p, WICBitmapEncoderNoCache);
		}
		if (SUCCEEDED(hr)) {
			hr = encoder->CreateNewFrame(&frame, nullptr);
		}
		if (SUCCEEDED(hr)) {
			hr = frame->Initialize(nullptr);
		}
		if (SUCCEEDED(hr)) {
			hr = frame->SetSize(a_image.width, a_image.height);
		}
		// 24-bit: drop the alpha (the frame is opaque)
		WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
		if (SUCCEEDED(hr)) {
			hr = frame->SetPixelFormat(&format);
		}
		if (SUCCEEDED(hr)) {
			if (format == GUID_WICPixelFormat24bppBGR) {
				std::vector<std::uint8_t> rgb(static_cast<std::size_t>(a_image.width) * a_image.height * 3);
				for (std::size_t i = 0, n = static_cast<std::size_t>(a_image.width) * a_image.height; i < n; ++i) {
					std::memcpy(&rgb[i * 3], &a_image.bgra[i * 4], 3);
				}
				hr = frame->WritePixels(a_image.height, a_image.width * 3, static_cast<UINT>(rgb.size()), rgb.data());
			} else {
				hr = E_FAIL;
			}
		}
		if (SUCCEEDED(hr)) {
			hr = frame->Commit();
		}
		if (SUCCEEDED(hr)) {
			hr = encoder->Commit();
		}
		if (FAILED(hr)) {
			spdlog::error("{} could not be written ({:08X})", Mal0SC::Paths::Utf8(a_file), static_cast<std::uint32_t>(hr));
			return false;
		}
		return true;
	}

	bool SaveDds(const Image& a_image, const std::filesystem::path& a_file)
	{
		if (a_image.empty()) {
			return false;
		}
		MakeFolder(a_file);

		// The same header Mal0 writes: DDSD_CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT, 32-bit
		// RGB + alpha (B, G, R, A in memory), one level.
		std::uint32_t header[32]{};
		header[0] = 0x20534444;  // "DDS "
		header[1] = 124;
		header[2] = 0x100F;
		header[3] = a_image.height;
		header[4] = a_image.width;
		header[5] = a_image.width * 4;
		header[19] = 32;          // pixel format size
		header[20] = 0x41;        // DDPF_RGB | DDPF_ALPHAPIXELS
		header[22] = 32;          // bits
		header[23] = 0x00FF0000;  // R
		header[24] = 0x0000FF00;  // G
		header[25] = 0x000000FF;  // B
		header[26] = 0xFF000000;  // A
		header[27] = 0x1000;      // DDSCAPS_TEXTURE

		std::ofstream out(a_file, std::ios::binary | std::ios::trunc);
		if (!out) {
			spdlog::error("{} could not be opened for writing", Mal0SC::Paths::Utf8(a_file));
			return false;
		}
		out.write(reinterpret_cast<const char*>(header), sizeof(header));
		out.write(reinterpret_cast<const char*>(a_image.bgra.data()), static_cast<std::streamsize>(a_image.bgra.size()));
		if (!out) {
			spdlog::error("{} could not be written", Mal0SC::Paths::Utf8(a_file));
			return false;
		}
		return true;
	}
}
