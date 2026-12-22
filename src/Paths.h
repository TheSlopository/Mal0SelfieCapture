#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

// Folder and file names with characters outside the PC's code page (a Windows user name, a localised
// Documents folder): std::filesystem::path::string() throws on those, which would take the game down.
namespace Mal0SC::Paths
{
	// for the log and selfies.json
	inline std::string Utf8(const std::filesystem::path& a_path)
	{
		try {
			const auto text = a_path.u8string();
			return std::string(reinterpret_cast<const char*>(text.data()), text.size());
		} catch (const std::system_error&) {
			return "(a path that is not valid text)";
		}
	}

	// from an ini, ours or the game's: UTF-8 if it is valid UTF-8, else the PC's code page
	inline std::filesystem::path FromText(std::string_view a_text)
	{
		try {
			return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(a_text.data()), a_text.size()));
		} catch (const std::system_error&) {
		}
		try {
			return std::filesystem::path(std::string(a_text));
		} catch (const std::system_error&) {
			return {};
		}
	}
}
