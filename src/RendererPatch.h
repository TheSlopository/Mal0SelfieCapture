#pragma once

#include <filesystem>
#include <fstream>
#include <istream>
#include <string>

// Mal0RendererPatch makes Mal0's own picture renderer run on 1.5.97. When it has, this plugin has
// nothing to do. Being installed is not enough: with a Mal0.dll it does not know, the patch changes
// nothing, and then the picture is still ours to take.
namespace Mal0SC::RendererPatch
{
	inline constexpr auto kModule = L"Mal0RendererPatch.dll";
	inline constexpr auto kLogName = L"Mal0RendererPatch.log";

	// The patch starts a fresh log each game start and ends it with one of these once her renderer runs
	// (the same words in every version since 0.1.0).
	inline bool SaysRendererIsOn(std::istream& a_log)
	{
		std::string line;
		while (std::getline(a_log, line)) {
			if (line.find("InstallHook done: Mal0's picture renderer is on") != std::string::npos ||
				line.find("its init installed the renderer itself") != std::string::npos) {
				return true;
			}
		}
		return false;
	}

	inline bool SaysRendererIsOn(const std::filesystem::path& a_logFile)
	{
		std::ifstream file(a_logFile, std::ios::binary);
		return file && SaysRendererIsOn(file);
	}
}
