#include "Capture.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <d3d11.h>
#include <dxgi.h>
#include <objbase.h>
#include <wincodec.h>

#include <ScreenGrab.h>
#include <spdlog/spdlog.h>

#include <atomic>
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

		std::mutex            g_lock;
		std::filesystem::path g_file;
		bool                  g_wanted = false;
		std::atomic<Result>   g_result{ Result::kNone };

		template <class T>
		void SafeRelease(T*& a_ptr)
		{
			if (a_ptr) {
				a_ptr->Release();
				a_ptr = nullptr;
			}
		}

		bool Grab(IDXGISwapChain* a_swapChain, const std::filesystem::path& a_file)
		{
			ID3D11Texture2D*     backBuffer = nullptr;
			ID3D11Device*        device = nullptr;
			ID3D11DeviceContext* context = nullptr;

			HRESULT hr = a_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer));
			if (FAILED(hr) || !backBuffer) {
				spdlog::error("capture: the swap chain gave no back buffer ({:08X})", static_cast<std::uint32_t>(hr));
				return false;
			}
			backBuffer->GetDevice(&device);
			if (device) {
				device->GetImmediateContext(&context);
			}

			bool ok = false;
			if (context) {
				D3D11_TEXTURE2D_DESC desc{};
				backBuffer->GetDesc(&desc);

				// WIC needs COM on this thread; the game's thread usually has it already.
				const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

				std::error_code ec;
				std::filesystem::create_directories(a_file.parent_path(), ec);

				// 24-bit BGR: the back buffer's alpha is not meant to be seen (it would make the PNG see-through).
				hr = DirectX::SaveWICTextureToFile(context, backBuffer, GUID_ContainerFormatPng, a_file.c_str(), &GUID_WICPixelFormat24bppBGR);
				if (SUCCEEDED(hr)) {
					spdlog::info("capture: {} x {} (format {}) written to {}", desc.Width, desc.Height, static_cast<int>(desc.Format), a_file.string());
					ok = true;
				} else {
					spdlog::error("capture: the picture could not be written to {} ({:08X}, back buffer {} x {}, format {})",
						a_file.string(), static_cast<std::uint32_t>(hr), desc.Width, desc.Height, static_cast<int>(desc.Format));
				}

				if (co == S_OK || co == S_FALSE) {
					CoUninitialize();
				}
			} else {
				spdlog::error("capture: no device context");
			}

			SafeRelease(context);
			SafeRelease(device);
			SafeRelease(backBuffer);
			return ok;
		}

		HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* a_swapChain, UINT a_syncInterval, UINT a_flags)
		{
			if (!(a_flags & DXGI_PRESENT_TEST)) {
				std::filesystem::path file;
				bool                  wanted = false;
				{
					std::scoped_lock lock(g_lock);
					if (g_wanted) {
						wanted = true;
						g_wanted = false;
						file = g_file;
					}
				}
				if (wanted) {
					g_result = Grab(a_swapChain, file) ? Result::kOk : Result::kFailed;
				}
				if (g_onFrame) {
					g_onFrame();
				}
			}
			return g_originalPresent(a_swapChain, a_syncInterval, a_flags);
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

	void Request(const std::filesystem::path& a_file)
	{
		std::scoped_lock lock(g_lock);
		g_file = a_file;
		g_wanted = true;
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
}
