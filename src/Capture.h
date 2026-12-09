#pragma once

// The back-buffer grab and the picture files. Kept free of CommonLib types: Capture.cpp is
// built against the Windows SDK's D3D11 / WIC headers instead.

#include <cstdint>
#include <filesystem>
#include <vector>

namespace Capture
{
	using FrameCallback = void (*)();

	// A picture in memory: top-down rows, 4 bytes a pixel in B, G, R, A order (alpha 255).
	struct Image
	{
		std::uint32_t             width = 0;
		std::uint32_t             height = 0;
		std::vector<std::uint8_t> bgra;

		[[nodiscard]] bool empty() const { return width == 0 || height == 0 || bgra.empty(); }
	};

	enum class Result
	{
		kNone,     // nothing asked, or the last result was already read
		kPending,  // asked, the next frame copies it
		kOk,
		kFailed
	};

	// Hooks IDXGISwapChain::Present on the game's swap chain. a_onFrame runs once per presented
	// frame (before the frame is shown), on the thread that presents.
	bool Install(void* a_swapChain, FrameCallback a_onFrame);

	// The next presented frame (as drawn, before Present) is copied into memory.
	void Request();

	// The outcome of the last Request; kOk / kFailed are reported once, then kNone.
	Result Poll();

	// The picture of the last kOk (moved out).
	Image TakeImage();

	// Turns the picture by a_degrees (positive = counter-clockwise) and crops it back to a full
	// frame of the same size, as a camera rolled the other way would have seen it.
	Image Tilt(const Image& a_image, float a_degrees);

	// Scaled to exactly a_width x a_height (WIC's Fant filter).
	Image Resize(const Image& a_image, std::uint32_t a_width, std::uint32_t a_height);

	bool SavePng(const Image& a_image, const std::filesystem::path& a_file);

	// An uncompressed 32-bit DDS (A8R8G8B8, no mipmaps): what Mal0 writes for her loading screens.
	bool SaveDds(const Image& a_image, const std::filesystem::path& a_file);
}
