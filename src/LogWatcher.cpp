#include "LogWatcher.h"

#include "Config.h"
#include "Paths.h"
#include "Selfie.h"

namespace Mal0SC::LogWatcher
{
	namespace
	{
		// Mal0.dll (4.20.0 to 4.36.0) writes, the moment the picture is due:
		//   selfie: her pose 06_cozy has settled after 1.12 s (head still for 0.30 s): the picture, from
		//   (8512, 1808, 254), 149 units from its aim point, lens fov 30 (39 deg across), level; ...
		const std::regex kSettled{
			R"(her pose (.+?) has settled after .*?the picture, from \((-?[0-9.]+), (-?[0-9.]+), (-?[0-9.]+)\), ([0-9.]+) units from its aim point, lens fov ([0-9.]+)(?: \(([0-9.]+) deg across\))?(?:, (?:level|tilted ([+-]?[0-9.]+) deg))?)",
			std::regex::optimize
		};

		// Same line, further on: "the lens turned 1.7 deg off the pose's aim to keep her head in the picture"
		const std::regex kLensTurn{ R"(the lens turned ([0-9.]+) deg off the pose's aim)", std::regex::optimize };

		// Earlier, when she picks it: "selfie: her shot: 07_butt (butt), a close-up, lens fov 50 ..."
		const std::regex kShot{ R"(her shot: (\S+) \(([^)]*)\)(, a close-up)?)", std::regex::optimize };

		std::string g_lastShotPose;
		bool        g_lastShotCloseUp = false;
		std::string g_lastShotIdea;

		void HandleLine(const std::string& a_line)
		{
			if (a_line.find("her shot: ") != std::string::npos) {
				std::smatch m;
				if (std::regex_search(a_line, m, kShot)) {
					g_lastShotPose = m[1].str();
					g_lastShotCloseUp = m[3].matched;
					g_lastShotIdea = m[2].str();
				}
				return;
			}
			if (a_line.find("has settled after") == std::string::npos) {
				if (Config::Get().debug && a_line.find("selfie:") != std::string::npos) {
					logger::info("Mal0 log: {}", a_line.substr(0, 300));
				}
				return;
			}

			std::smatch m;
			if (!std::regex_search(a_line, m, kSettled)) {
				logger::warn("a 'settled' line in Mal0's log that this plugin cannot read (a newer Mal0?): {}", a_line.substr(0, 400));
				return;
			}

			Selfie::Shot shot;
			shot.pose = m[1].str();
			shot.camera = RE::NiPoint3{ std::stof(m[2].str()), std::stof(m[3].str()), std::stof(m[4].str()) };
			shot.aimDistance = std::stof(m[5].str());
			shot.fov = std::stof(m[6].str());
			shot.acrossDegrees = m[7].matched ? std::stof(m[7].str()) : 0.0f;
			const bool sameShot = !g_lastShotPose.empty() && shot.pose.starts_with(g_lastShotPose);
			shot.closeUp = sameShot && g_lastShotCloseUp;
			shot.idea = sameShot ? g_lastShotIdea : std::string{};
			shot.tiltDegrees = m[8].matched ? std::stof(m[8].str()) : 0.0f;
			if (std::smatch turn; std::regex_search(a_line, turn, kLensTurn)) {
				shot.lensTurn = std::stof(turn[1].str());
			}
			logger::info("Mal0 settled into {}: camera ({:.0f}, {:.0f}, {:.0f}), {:.0f} units from its aim, fov {:.0f} ({:.0f} deg across){}, {}, idea {}, lens turned {:.1f} deg toward her head",
				shot.pose, shot.camera.x, shot.camera.y, shot.camera.z, shot.aimDistance, shot.fov, shot.acrossDegrees, shot.closeUp ? ", a close-up" : "",
				shot.tiltDegrees != 0.0f ? std::format("tilted {:+.0f} deg", shot.tiltDegrees) : "level"s, shot.idea.empty() ? "?"s : shot.idea, shot.lensTurn);
			Selfie::Queue(std::move(shot));
		}

		void Run()
		{
			const auto& config = Config::Get();
			const auto  path = config.logFile;

			std::error_code ec;
			// Only what is written from now on; Mal0 starts a fresh log each game start.
			std::uintmax_t offset = std::filesystem::exists(path, ec) ? std::filesystem::file_size(path, ec) : 0;
			if (ec) {
				offset = 0;
			}
			std::string partial;
			bool        reportedMissing = false;

			logger::info("following {} from byte {}", Paths::Utf8(path), offset);

			for (;;) {
				std::this_thread::sleep_for(std::chrono::milliseconds(config.pollMs));

				const auto size = std::filesystem::file_size(path, ec);
				if (ec) {
					if (!reportedMissing) {
						logger::warn("{} is not there (yet): waiting for it", Paths::Utf8(path));
						reportedMissing = true;
					}
					offset = 0;
					partial.clear();
					continue;
				}
				reportedMissing = false;

				if (size < offset) {  // a new log was started
					offset = 0;
					partial.clear();
				}
				if (size == offset) {
					continue;
				}

				// MSVC's streams open files shared, so Mal0 keeps writing while this reads.
				std::ifstream file(path, std::ios::binary);
				if (!file) {
					continue;
				}
				file.seekg(static_cast<std::streamoff>(offset));
				std::string chunk(static_cast<std::size_t>(size - offset), '\0');
				file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
				chunk.resize(static_cast<std::size_t>(file.gcount()));
				offset += chunk.size();

				partial += chunk;
				std::size_t start = 0;
				for (auto nl = partial.find('\n'); nl != std::string::npos; nl = partial.find('\n', start)) {
					auto line = partial.substr(start, nl - start);
					if (!line.empty() && line.back() == '\r') {
						line.pop_back();
					}
					HandleLine(line);
					start = nl + 1;
				}
				partial.erase(0, start);
			}
		}
	}

	void Start()
	{
		std::thread(Run).detach();
	}
}
