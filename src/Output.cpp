#include "Output.h"

#include "Config.h"

namespace Mal0SC::Output
{
	namespace
	{
		// Mal0.dll 4.20.0 (selfie writer): thumbs 320 x 180, the loading-screen texture 1280 x 720.
		constexpr std::uint32_t kThumbWidth = 320;
		constexpr std::uint32_t kThumbHeight = 180;
		constexpr std::uint32_t kScreenWidth = 1280;
		constexpr std::uint32_t kScreenHeight = 720;
		constexpr auto          kScreenFolder = R"(textures\Mal0\Selfies\)"sv;

		std::mutex g_fileLock;  // selfies.json is appended by one writer at a time

		RE::Setting* GameSetting(const char* a_name)
		{
			if (const auto prefs = RE::INIPrefSettingCollection::GetSingleton()) {
				if (const auto s = prefs->GetSetting(a_name)) {
					return s;
				}
			}
			if (const auto ini = RE::INISettingCollection::GetSingleton()) {
				return ini->GetSetting(a_name);
			}
			return nullptr;
		}

		std::string JsonEscape(std::string_view a_text)
		{
			std::string out;
			for (const char c : a_text) {
				if (c == '"' || c == '\\') {
					out += '\\';
					out += c;
				} else if (static_cast<unsigned char>(c) >= 0x20) {
					out += c;
				}
			}
			return out;
		}

		std::string GameDate()
		{
			const auto calendar = RE::Calendar::GetSingleton();
			if (!calendar) {
				return {};
			}
			// Mal0: "{}{} of {}, 4E {}" - e.g. "17th of Last Seed, 4E 201"
			return std::format("{}{} of {}, 4E {}", static_cast<int>(calendar->GetDay()), calendar->GetOrdinalSuffix(),
				calendar->GetMonthName(), calendar->GetYear());
		}

		std::string Place()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return {};
			}
			if (const auto location = player->GetCurrentLocation()) {
				if (const auto name = location->GetName(); name && *name) {
					return name;
				}
			}
			if (const auto cell = player->GetParentCell()) {
				if (const auto name = cell->GetName(); name && *name) {
					return name;
				}
			}
			return "Skyrim";
		}

		std::filesystem::path MyGamesMal0()
		{
			if (auto dir = logger::log_directory()) {
				return dir->parent_path() / "Mal0";
			}
			return std::filesystem::path("Mal0");
		}

		struct ShotName
		{
			std::filesystem::path folder;  // where the picture goes
			std::string           stem;    // file name without ".png", e.g. "ScreenShot164"
		};

		// The game's own screenshot name and its next free number, as Mal0 names hers; the game's
		// counter moves past it so your own next screenshot does not overwrite it. The game's
		// sScreenShotBaseName may be a bare name ("ScreenShot", relative to the game folder) or a
		// whole path ("E:\...\Skyrim Special Edition\ScreenShot"): only its last part names the
		// file, the rest is the folder.
		ShotName NextScreenshotName(const std::filesystem::path& a_gameDir, const std::filesystem::path& a_override)
		{
			std::filesystem::path base = "ScreenShot";
			if (const auto s = GameSetting("sScreenShotBaseName:Display"); s && s->GetString() && *s->GetString()) {
				base = s->GetString();
			}
			ShotName result;
			std::string prefix = base.filename().string();
			if (prefix.empty()) {
				prefix = "ScreenShot";
			}
			if (!a_override.empty()) {
				result.folder = a_override;
			} else if (base.has_parent_path()) {
				result.folder = base.is_absolute() ? base.parent_path() : a_gameDir / base.parent_path();
			} else {
				result.folder = a_gameDir;
			}

			const auto   indexSetting = GameSetting("iScreenShotIndex:Display");
			std::int32_t index = indexSetting ? indexSetting->data.i : 0;
			std::error_code ec;
			for (int guard = 0; guard < 100000; ++guard, ++index) {
				if (!std::filesystem::exists(result.folder / std::format("{}{}.png", prefix, index), ec)) {
					break;
				}
			}
			if (indexSetting) {
				indexSetting->data.i = index + 1;
			}
			result.stem = std::format("{}{}", prefix, index);
			return result;
		}

		void AppendJson(const std::filesystem::path& a_file, const std::string& a_line)
		{
			std::scoped_lock lock(g_fileLock);
			std::string      content;
			{
				std::ifstream in(a_file, std::ios::binary);
				if (in) {
					content.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
				}
			}
			// Mal0 keeps "[", one entry a line, "]"; her loading screens read it line by line.
			auto trimEnd = [&] {
				while (!content.empty() && std::isspace(static_cast<unsigned char>(content.back()))) {
					content.pop_back();
				}
			};
			trimEnd();
			if (!content.empty() && content.back() == ']') {
				content.pop_back();
				trimEnd();
			}
			if (content.empty()) {
				content = "[";
			}
			if (content.back() != '[') {
				content += ",";
			}
			content += "\n" + a_line + "\n]\n";

			std::error_code ec;
			std::filesystem::create_directories(a_file.parent_path(), ec);
			const auto    temp = std::filesystem::path(a_file).concat(".tmp");
			std::ofstream out(temp, std::ios::binary | std::ios::trunc);
			out << content;
			out.close();
			if (!out) {
				logger::error("{} could not be written", temp.string());
				return;
			}
			std::filesystem::rename(temp, a_file, ec);
			if (ec) {
				logger::error("{} could not be replaced: {}", a_file.string(), ec.message());
			}
		}

		void Notify(std::string a_text)
		{
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([text = std::move(a_text)] { RE::SendHUDMessage::ShowHUDMessage(text.c_str()); });
			}
		}
	}

	void Write(Capture::Image a_image, Meta a_meta)
	{
		const auto& config = Config::Get();
		const auto  her = Config::ReadMal0Settings();
		if (!her.savePictures) {
			logger::info("Mal0's bSavePictures is off: no files (as she does it)");
			return;
		}

		const auto mal0Dir = MyGamesMal0();
		const auto gameDir = std::filesystem::current_path();
		const auto shot = NextScreenshotName(gameDir, config.outputDir);
		const auto pictureDir = shot.folder;
		const auto name = shot.stem;
		const auto date = GameDate();
		const auto place = Place();

		std::thread([image = std::move(a_image), meta = std::move(a_meta), mal0Dir, gameDir, pictureDir, name, date, place,
						toast = config.notify && her.toast, screens = config.loadingScreens]() mutable {
			const auto started = std::chrono::steady_clock::now();
			if (std::abs(meta.tiltDegrees) > 0.05f) {
				image = Capture::Tilt(image, meta.tiltDegrees * Config::Get().tiltDirection);
			}

			auto picture = pictureDir / (name + ".png");
			if (!Capture::SavePng(image, picture)) {
				picture = mal0Dir / (name + ".png");
				logger::warn("the game folder could not be written: the picture went to {}", picture.string());
				if (!Capture::SavePng(image, picture)) {
					logger::error("the picture could not be written anywhere");
					return;
				}
			}

			if (screens) {
				const auto thumb = mal0Dir / "thumbs" / (name + ".png");
				Capture::SavePng(Capture::Resize(image, kThumbWidth, kThumbHeight), thumb);

				const auto screenRel = std::string(kScreenFolder) + name + ".dds";
				const auto screenFile = gameDir / "Data" / screenRel;
				if (Capture::SaveDds(Capture::Resize(image, kScreenWidth, kScreenHeight), screenFile)) {
					const auto now = std::time(nullptr);
					std::tm    t{};
					localtime_s(&t, &now);
					const auto line = std::format(
						R"(  {{"file": "{}", "screen": "{}", "thumb": "{}", "date": "{}", "place": "{}", "pose": "{}", "idea": "{}", "taken": "{:04}-{:02}-{:02} {:02}:{:02}:{:02}"}})",
						JsonEscape(picture.string()), JsonEscape(screenRel), JsonEscape(thumb.string()), JsonEscape(date), JsonEscape(place),
						JsonEscape(meta.pose), JsonEscape(meta.idea), t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
					AppendJson(mal0Dir / "selfies.json", line);
				}
			}

			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
			logger::info("selfie {} written: {}{} ({} ms; {}, {}{})", meta.pose, picture.string(), screens ? " + thumb, loading screen, selfies.json" : "",
				ms, date, place, std::abs(meta.tiltDegrees) > 0.05f ? std::format(", tilted {:+.0f} deg", meta.tiltDegrees) : "");
			if (toast) {
				Notify("Screenshot taken");
			}
		}).detach();
	}
}
