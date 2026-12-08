#pragma once

// The back-buffer grab. Kept free of CommonLib types: Capture.cpp is built against the
// Windows SDK's D3D11 / WIC headers instead.

#include <filesystem>

namespace Capture
{
	using FrameCallback = void (*)();

	enum class Result
	{
		kNone,     // nothing asked, or the last result was already read
		kPending,  // asked, the next frame writes it
		kOk,
		kFailed
	};

	// Hooks IDXGISwapChain::Present on the game's swap chain. a_onFrame runs once per presented
	// frame (before the frame is shown), on the thread that presents.
	bool Install(void* a_swapChain, FrameCallback a_onFrame);

	// The next presented frame (as drawn, before Present) is written to a_file as a PNG.
	void Request(const std::filesystem::path& a_file);

	// The outcome of the last Request; kOk / kFailed are reported once, then kNone.
	Result Poll();
}
