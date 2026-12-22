#pragma once

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <system_error>

// Opens this plugin's own log. CommonLib's SKSE::Init would, but it turns the path into plain text,
// which throws (and closes the game) when the Documents path has characters outside the PC's code
// page, such as a Windows user name in another alphabet.
namespace Mal0SC::Log
{
	inline void Open()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir) {
			return;
		}
		std::error_code ec;
		std::filesystem::create_directories(*dir, ec);

		static std::ofstream file;  // open for as long as the game runs
		file.open(*dir / L"Mal0SelfieCapture.log", std::ios::binary | std::ios::trunc);
		if (!file) {
			return;
		}
		auto log = std::make_shared<spdlog::logger>("global", std::make_shared<spdlog::sinks::ostream_sink_mt>(file, true));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%T.%e] [%-5t] [%L] %v");
	}
}
