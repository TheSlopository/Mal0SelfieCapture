#include "Config.h"

#include "Paths.h"

namespace Mal0SC
{
	namespace
	{
		constexpr auto kIniPath = "Data/SKSE/Plugins/Mal0SelfieCapture.ini"sv;

		std::string Trim(std::string_view a_text)
		{
			const auto first = a_text.find_first_not_of(" \t\r\n");
			if (first == std::string_view::npos) {
				return {};
			}
			const auto last = a_text.find_last_not_of(" \t\r\n");
			return std::string(a_text.substr(first, last - first + 1));
		}

		std::string Lower(std::string a_text)
		{
			std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_text;
		}

		bool ToBool(const std::string& a_value)
		{
			const auto v = Lower(a_value);
			return v == "1" || v == "true" || v == "yes" || v == "on";
		}

		std::filesystem::path MyGamesDir()
		{
			// SKSE's log folder is Documents\My Games\Skyrim Special Edition\SKSE
			if (auto dir = logger::log_directory()) {
				return dir->parent_path();
			}
			return {};
		}
	}

	Config& Config::Get()
	{
		static Config instance;
		return instance;
	}

	void Config::Load()
	{
		std::ifstream file{ std::string(kIniPath) };
		if (!file) {
			logger::warn("{} not found: defaults", kIniPath);
		}

		std::string line;
		while (file && std::getline(file, line)) {
			const auto trimmed = Trim(line);
			if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#' || trimmed[0] == '[') {
				continue;
			}
			const auto eq = trimmed.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			const auto key = Lower(Trim(std::string_view(trimmed).substr(0, eq)));
			const auto value = Trim(std::string_view(trimmed).substr(eq + 1));

			try {
				if (key == "benabled") {
					enabled = ToBool(value);
				} else if (key == "bskiponsupportedgame") {
					skipOnSupportedGame = ToBool(value);
				} else if (key == "slogfile") {
					logFile = Paths::FromText(value);
				} else if (key == "soutputfolder") {
					// Removed in 0.1.2: Mal0's album (4.37.0) only deletes pictures that are where she puts them.
					if (!value.empty()) {
						logger::warn("ini: sOutputFolder is no longer used, pictures go where Mal0 puts her own");
					}
				} else if (key == "bloadingscreens") {
					loadingScreens = ToBool(value);
				} else if (key == "itiltdirection") {
					tiltDirection = std::stoi(value) < 0 ? -1.0f : 1.0f;
				} else if (key == "isettleframes") {
					settleFrames = std::clamp(std::stoi(value), 1, 120);
				} else if (key == "bhidehud") {
					hideHud = ToBool(value);
				} else if (key == "bhideprops") {
					hideProps = ToBool(value);
				} else if (key == "bnotify") {
					notify = ToBool(value);
				} else if (key == "ipollms") {
					pollMs = std::clamp(std::stoi(value), 5, 500);
				} else if (key == "fforwardnudge") {
					forwardNudge = std::stof(value);
				} else if (key == "irotationconvention") {
					rotationConvention = std::clamp(std::stoi(value), -1, 3);
				} else if (key == "bdebug") {
					debug = ToBool(value);
				}
			} catch (const std::exception&) {
				logger::warn("ini: {} = {} is not a valid value, kept the default", key, value);
			}
		}

		const auto myGames = MyGamesDir();
		if (logFile.empty()) {
			logFile = myGames / "SKSE" / "Mal0.log";
		}

		logger::info("settings: enabled {}, skip on 1.6.1170 {}, Mal0 log {}, loading screens {}, tilt direction {}, settle {} frames, hide HUD {}, hide props {}, notify {}, poll {} ms, nudge {}, rotation convention {}, debug {}",
			enabled, skipOnSupportedGame, Paths::Utf8(logFile), loadingScreens, tiltDirection, settleFrames, hideHud, hideProps, notify, pollMs, forwardNudge, rotationConvention, debug);
	}

	Config::Mal0Settings Config::ReadMal0Settings()
	{
		Mal0Settings  s;
		std::ifstream file{ "Data/SKSE/Plugins/Mal0Menu.ini" };
		std::string   line;
		bool          inSelfie = false;
		while (file && std::getline(file, line)) {
			const auto trimmed = Trim(line);
			if (trimmed.empty() || trimmed[0] == ';') {
				continue;
			}
			if (trimmed[0] == '[') {
				inSelfie = Lower(trimmed) == "[selfie]";
				continue;
			}
			const auto eq = trimmed.find('=');
			if (!inSelfie || eq == std::string::npos) {
				continue;
			}
			const auto key = Lower(Trim(std::string_view(trimmed).substr(0, eq)));
			const auto value = Trim(std::string_view(trimmed).substr(eq + 1));
			if (key == "bsavepictures") {
				s.savePictures = ToBool(value);
			} else if (key == "btoast") {
				s.toast = ToBool(value);
			}
		}
		return s;
	}
}
