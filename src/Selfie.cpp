#include "Selfie.h"

#include "Capture.h"
#include "Config.h"
#include "Output.h"

namespace Mal0SC::Selfie
{
	namespace
	{
		constexpr auto kMal0Plugin = "UBE_Mal0_Follower.esp"sv;
		constexpr auto kHeadNode = "NPC Head [Head]"sv;
		// Her floating props, hung in the world while she poses (Mal0SelfieCamera.nif sits at the
		// camera's own spot and would block the lens).
		constexpr std::array kPropNodes{ "Mal0SelfieCamera"sv, "Mal0SelfieScreen"sv };

		constexpr int   kTicksPerCandidate = 2;
		constexpr int   kCaptureTimeoutTicks = 60;
		constexpr float kAcceptDegrees = 5.0f;

		enum class Phase
		{
			kIdle,
			kCalibrate,
			kSettle,
			kWait
		};

		struct State
		{
			Phase        phase = Phase::kIdle;
			Shot         shot;
			RE::NiPoint3 aim;
			RE::NiPoint3 dir;
			float        savedFov = 0.0f;
			float        fovSetting = 30.0f;  // the game's FOV number, corrected toward her picture's width
			bool         fovLogged = false;
			bool         hidMenus = false;
			int          ticks = 0;
			int          phaseTicks = 0;
			int          candidate = 0;
			int          bestCandidate = 0;
			float        bestError = 999.0f;
			std::vector<RE::NiPointer<RE::NiAVObject>> hiddenProps;
		};

		State             g_state;
		std::atomic<bool> g_active{ false };
		std::atomic<bool> g_tickQueued{ false };
		int               g_convention = -1;  // FreeCameraState::rotation layout, once known

		float Length(const RE::NiPoint3& a_v) { return std::sqrt(a_v.x * a_v.x + a_v.y * a_v.y + a_v.z * a_v.z); }

		RE::NiPoint3 Normalized(const RE::NiPoint3& a_v)
		{
			const auto len = Length(a_v);
			return len > 1e-4f ? RE::NiPoint3{ a_v.x / len, a_v.y / len, a_v.z / len } : RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
		}

		float AngleDegrees(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b)
		{
			const auto a = Normalized(a_a);
			const auto b = Normalized(a_b);
			const auto dot = std::clamp(a.x * b.x + a.y * b.y + a.z * b.z, -1.0f, 1.0f);
			return std::acos(dot) * 57.29578f;
		}

		RE::Actor* FindMal0(const RE::NiPoint3& a_near)
		{
			RE::Actor* best = nullptr;
			float      bestDistance = 1e30f;
			const auto fromMal0 = [](const RE::TESForm* a_form) {
				const auto file = a_form ? a_form->GetFile(0) : nullptr;
				return file && _stricmp(std::string(file->GetFilename()).c_str(), kMal0Plugin.data()) == 0;
			};
			if (const auto lists = RE::ProcessLists::GetSingleton()) {
				lists->ForEachHighActor([&](RE::Actor* a_actor) {
					if (a_actor && !a_actor->IsPlayerRef() && a_actor->Is3DLoaded() &&
						(fromMal0(a_actor->GetActorBase()) || fromMal0(a_actor))) {
						const auto d = a_actor->GetPosition().GetDistance(a_near);
						if (d < bestDistance) {
							bestDistance = d;
							best = a_actor;
						}
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			return best;
		}

		// Mal0's pose table (SKSE\Plugins\Mal0Menu_Selfie.txt): her camera and aim point for each of
		// her own poses (and close-ups), in her own frame (x right, y front, z up).
		struct TableShot
		{
			RE::NiPoint3 camera;
			RE::NiPoint3 aim;
		};

		struct Table
		{
			bool                                    loaded = false;
			std::vector<std::pair<std::string, int>> poseRanks;   // name -> rank
			std::vector<std::pair<int, TableShot>>   poses;       // rank -> shot
			std::vector<std::pair<int, TableShot>>   closeUps;    // rank -> shot
		};

		Table g_table;

		void LoadTable()
		{
			if (g_table.loaded) {
				return;
			}
			g_table.loaded = true;
			std::ifstream file{ "Data/SKSE/Plugins/Mal0Menu_Selfie.txt" };
			if (!file) {
				logger::warn("Mal0Menu_Selfie.txt not found: aiming at her body for every pose");
				return;
			}
			std::string line;
			while (std::getline(file, line)) {
				std::istringstream in(line);
				std::string        kind;
				in >> kind;
				try {
					if (kind == "pose") {
						int         rank;
						std::string name, idea;
						TableShot   shot;
						in >> rank >> name >> idea >> shot.camera.x >> shot.camera.y >> shot.camera.z >> shot.aim.x >> shot.aim.y >> shot.aim.z;
						if (in) {
							g_table.poseRanks.emplace_back(name, rank);
							g_table.poses.emplace_back(rank, shot);
						}
					} else if (kind == "close") {
						int          rank;
						std::string  bone;
						RE::NiPoint3 point;
						TableShot    shot;
						in >> rank >> bone >> point.x >> point.y >> point.z >> shot.camera.x >> shot.camera.y >> shot.camera.z >> shot.aim.x >> shot.aim.y >> shot.aim.z;
						if (in) {
							g_table.closeUps.emplace_back(rank, shot);
						}
					}
				} catch (...) {
				}
			}
			logger::info("pose table: {} poses, {} close-ups", g_table.poses.size(), g_table.closeUps.size());
		}

		std::optional<TableShot> FindTableShot(const std::string& a_pose, bool a_closeUp)
		{
			LoadTable();
			// the settled line may say "07_butt close-up": the name is the first word
			const auto name = a_pose.substr(0, a_pose.find(' '));
			const auto rank = std::ranges::find(g_table.poseRanks, name, &std::pair<std::string, int>::first);
			if (rank == g_table.poseRanks.end()) {
				return std::nullopt;
			}
			const auto& list = a_closeUp ? g_table.closeUps : g_table.poses;
			const auto  it = std::ranges::find(list, rank->second, &std::pair<int, TableShot>::first);
			return it != list.end() ? std::optional(it->second) : std::nullopt;
		}

		RE::NiPoint3 NodePosition(RE::Actor* a_actor, std::string_view a_node, const RE::NiPoint3& a_fallback)
		{
			if (const auto root = a_actor->Get3D()) {
				if (const auto node = root->GetObjectByName(RE::BSFixedString(a_node.data()))) {
					return node->world.translate;
				}
			}
			return a_fallback;
		}

		// Mal0 logs the camera's spot and its distance to the point it looks at, not the point.
		// For her own poses the table has both; she moves the camera along that line (a longer
		// or wider lens) and round her, so the camera's height over the aim point scales with the
		// logged distance and the rest of the way is level, toward her. Pack poses have no table
		// entry: the aim is between her head and pelvis.
		RE::NiPoint3 SolveAim(const Shot& a_shot, RE::Actor* a_mal0)
		{
			const auto feet = a_mal0->GetPosition();
			const auto head = NodePosition(a_mal0, kHeadNode, feet + RE::NiPoint3{ 0.0f, 0.0f, 120.0f });
			const auto pelvis = NodePosition(a_mal0, "NPC Pelvis [Pelv]"sv, feet + RE::NiPoint3{ 0.0f, 0.0f, 60.0f });

			if (const auto table = FindTableShot(a_shot.pose, a_shot.closeUp)) {
				const auto  diff = table->camera - table->aim;
				const float length = Length(diff);
				const float d = a_shot.aimDistance;
				if (length > 1.0f && d > 1.0f) {
					const float scale = d / length;
					const float rise = diff.z * scale;  // camera over the aim point
					const float level = std::sqrt(std::max(d * d - rise * rise, 0.0f));
					auto        toward = RE::NiPoint3{ feet.x - a_shot.camera.x, feet.y - a_shot.camera.y, 0.0f };
					toward = Normalized(toward);
					RE::NiPoint3 aim{ a_shot.camera.x + toward.x * level, a_shot.camera.y + toward.y * level, a_shot.camera.z - rise };
					logger::info("aim ({}{}): table camera {:.0f} over its aim, x {:.2f} -> {:.0f} over; aim {:.0f} above her feet (head {:.0f}, pelvis {:.0f})",
						a_shot.pose, a_shot.closeUp ? ", close-up" : "", diff.z, scale, rise, aim.z - feet.z, head.z - feet.z, pelvis.z - feet.z);
					return aim;
				}
			}

			RE::NiPoint3 aim{ (head.x + pelvis.x) * 0.5f, (head.y + pelvis.y) * 0.5f, (head.z + pelvis.z) * 0.5f };
			logger::info("aim ({}, not in her table): between her head and pelvis, {:.0f} above her feet (head {:.0f}, pelvis {:.0f})",
				a_shot.pose, aim.z - feet.z, head.z - feet.z, pelvis.z - feet.z);
			return aim;
		}

		void SetPoint(RE::BSTPoint2<float>& a_point, float a_x, float a_y)
		{
			a_point.x = a_x;
			a_point.y = a_y;
		}

		RE::FreeCameraState* FreeCamera()
		{
			const auto camera = RE::PlayerCamera::GetSingleton();
			const auto state = camera ? camera->currentState.get() : nullptr;
			return state && state->id == RE::CameraStates::kFree ? static_cast<RE::FreeCameraState*>(state) : nullptr;
		}

		// FreeCameraState keeps two angles; which is pitch and which way it turns is worked out
		// once, by trying each layout and reading where the render camera really looks.
		void Aim(RE::FreeCameraState* a_free, const RE::NiPoint3& a_dir, int a_convention)
		{
			const float pitch = std::asin(std::clamp(-a_dir.z, -1.0f, 1.0f));  // positive = looking down
			const float yaw = std::atan2(a_dir.x, a_dir.y);                    // 0 = north, clockwise
			switch (a_convention) {
			case 0: SetPoint(a_free->rotation, pitch, yaw); break;
			case 1: SetPoint(a_free->rotation, -pitch, yaw); break;
			case 2: SetPoint(a_free->rotation, yaw, pitch); break;
			default: SetPoint(a_free->rotation, yaw, -pitch); break;
			}
		}

		void Place(RE::FreeCameraState* a_free, int a_convention)
		{
			const auto& config = Config::Get();
			auto        pos = g_state.shot.camera;
			if (config.forwardNudge != 0.0f) {
				pos += g_state.dir * config.forwardNudge;
			}
			a_free->translation = pos;
			SetPoint(a_free->zUpDown, 0.0f, 0.0f);
			a_free->verticalDirection = 0;
			Aim(a_free, g_state.dir, a_convention);
			if (const auto camera = RE::PlayerCamera::GetSingleton()) {
				camera->GetRuntimeData2().worldFOV = g_state.fovSetting;
			}
		}

		float MeasureError()
		{
			const auto camera = RE::Main::WorldRootCamera();
			if (!camera) {
				return 999.0f;
			}
			// A Gamebryo camera looks along its own X axis.
			const auto forward = camera->world.rotate.GetVectorX();
			return AngleDegrees(forward, g_state.dir);
		}

		// The picture's real width, from the render camera's frustum (tangents at unit distance).
		float MeasureAcross()
		{
			const auto camera = RE::Main::WorldRootCamera();
			if (!camera) {
				return 0.0f;
			}
			const auto& f = camera->GetRuntimeData2().viewFrustum;
			return (std::atan(f.fRight) - std::atan(f.fLeft)) * 57.29578f;
		}

		// The width the camera needs. A tilted picture is turned and cropped afterwards (the game's
		// camera does not roll), and the crop takes away a part of it, so for those the camera takes
		// in that much more: after the crop the picture is as wide as hers, with nothing lost.
		float TargetAcross()
		{
			const auto& s = g_state;
			const float across = s.shot.acrossDegrees;
			const auto  camera = RE::Main::WorldRootCamera();
			if (across <= 0.0f || std::abs(s.shot.tiltDegrees) < 0.05f || !camera) {
				return across;
			}
			const auto& f = camera->GetRuntimeData2().viewFrustum;
			const float wide = f.fRight - f.fLeft;
			const float high = f.fTop - f.fBottom;
			const float aspect = high > 0.0f ? wide / high : 16.0f / 9.0f;
			const float t = std::abs(s.shot.tiltDegrees) * 0.01745329f;
			const float zoom = std::cos(t) + std::max(aspect, 1.0f / aspect) * std::sin(t);  // as Capture::Tilt crops
			return 2.0f * std::atan(zoom * std::tan(across * 0.5f * 0.01745329f)) * 57.29578f;
		}

		// Mal0's lens number is the console's fov; the log also gives the width her picture has.
		// The game's own number does not map to that 1 : 1 on every screen, so it is nudged until
		// the frame is as wide as hers.
		void AdjustFov()
		{
			auto&       s = g_state;
			const float target = TargetAcross();
			const float actual = MeasureAcross();
			if (target <= 0.0f || actual <= 1.0f) {
				return;
			}
			if (!s.fovLogged) {
				logger::info("lens: fov {:.1f} gives {:.1f} deg across, her picture has {:.0f}{}", s.fovSetting, actual, s.shot.acrossDegrees,
					target != s.shot.acrossDegrees ? std::format(" ({:.1f} before the tilt's crop)", target) : ""s);
				s.fovLogged = true;
			}
			if (std::abs(actual - target) > 0.3f) {
				s.fovSetting = std::clamp(s.fovSetting * target / actual, 5.0f, 150.0f);
			}
		}

		void Finish(bool a_ok, std::string_view a_why)
		{
			const auto camera = RE::PlayerCamera::GetSingleton();
			if (camera && camera->IsInFreeCameraMode()) {
				camera->ToggleFreeCameraMode(false);
			}
			if (camera) {
				camera->GetRuntimeData2().worldFOV = g_state.savedFov;
			}
			if (g_state.hidMenus) {
				if (const auto ui = RE::UI::GetSingleton()) {
					ui->ShowMenus(true);
				}
			}
			for (auto& prop : g_state.hiddenProps) {
				if (prop) {
					prop->SetAppCulled(false);
				}
			}

			if (a_ok) {
				logger::info("selfie {}: picture taken ({} frames), camera back", g_state.shot.pose, g_state.ticks);
			} else {
				logger::warn("selfie {}: no picture - {} ({} frames)", g_state.shot.pose, a_why, g_state.ticks);
			}

			g_state = State{};
			g_active = false;
		}

		void Tick()
		{
			g_tickQueued = false;
			if (!g_active) {
				return;
			}
			auto& s = g_state;
			++s.ticks;
			++s.phaseTicks;

			if (const auto ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
				return Finish(false, "a menu opened");
			}
			const auto free = FreeCamera();
			if (!free) {
				return Finish(false, "the free camera was left");
			}

			switch (s.phase) {
			case Phase::kCalibrate:
				{
					AdjustFov();
					if (s.phaseTicks <= kTicksPerCandidate) {
						Place(free, s.candidate);
						return;
					}
					const auto err = MeasureError();
					logger::info("camera layout {}: the view is {:.1f} deg off the aim", s.candidate, err);
					if (err < s.bestError) {
						s.bestError = err;
						s.bestCandidate = s.candidate;
					}
					if (err <= kAcceptDegrees || s.candidate == 3) {
						if (s.bestError > 20.0f) {
							return Finish(false, std::format("the free camera could not be turned toward her (best {:.0f} deg off)", s.bestError));
						}
						g_convention = s.bestCandidate;
						logger::info("camera layout {} it is ({:.1f} deg); set iRotationConvention = {} in the ini to skip this step", g_convention, s.bestError, g_convention);
						s.phase = Phase::kSettle;
						s.phaseTicks = 0;
						Place(free, g_convention);
						return;
					}
					++s.candidate;
					s.phaseTicks = 0;
					Place(free, s.candidate);
					return;
				}
			case Phase::kSettle:
				AdjustFov();
				Place(free, g_convention);
				if (s.phaseTicks >= Config::Get().settleFrames) {
					if (Config::Get().debug) {
						logger::info("before the picture: the view is {:.1f} deg off the aim", MeasureError());
					}
					{
						logger::info("lens at the picture: fov {:.1f}, {:.1f} deg across (wanted {:.1f}; hers {:.0f})", s.fovSetting, MeasureAcross(), TargetAcross(), s.shot.acrossDegrees);
					}
					Capture::Request();
					s.phase = Phase::kWait;
					s.phaseTicks = 0;
				}
				return;
			case Phase::kWait:
				{
					Place(free, g_convention);
					const auto r = Capture::Poll();
					if (r == Capture::Result::kOk) {
						Output::Write(Capture::TakeImage(), Output::Meta{ s.shot.pose, s.shot.idea, s.shot.tiltDegrees });
						return Finish(true, {});
					}
					if (r == Capture::Result::kFailed) {
						return Finish(false, "the picture could not be copied (see above)");
					}
					if (s.phaseTicks > kCaptureTimeoutTicks) {
						return Finish(false, "the picture did not come back in time");
					}
					return;
				}
			default:
				return;
			}
		}

		void Begin(Shot a_shot)
		{
			const auto& config = Config::Get();
			if (g_active) {
				logger::info("selfie {}: one is still being taken", a_shot.pose);
				return;
			}
			const auto camera = RE::PlayerCamera::GetSingleton();
			const auto ui = RE::UI::GetSingleton();
			if (!camera || !ui || !RE::PlayerCharacter::GetSingleton()) {
				return;
			}
			if (ui->GameIsPaused()) {
				logger::info("selfie {}: skipped, a menu is open", a_shot.pose);
				return;
			}
			if (camera->IsInFreeCameraMode()) {
				logger::info("selfie {}: skipped, you are in the free camera yourself", a_shot.pose);
				return;
			}
			const auto mal0 = FindMal0(a_shot.camera);
			if (!mal0) {
				logger::warn("selfie {}: Mal0 (from {}) is not loaded near the camera", a_shot.pose, kMal0Plugin);
				return;
			}

			g_state = State{};
			auto& s = g_state;
			s.shot = std::move(a_shot);
			s.aim = SolveAim(s.shot, mal0);
			s.dir = Normalized(s.aim - s.shot.camera);
			if (s.shot.lensTurn > 0.05f) {
				// her own correction: turn toward her head by as much as she did
				const auto feet = mal0->GetPosition();
				const auto head = NodePosition(mal0, kHeadNode, feet + RE::NiPoint3{ 0.0f, 0.0f, 120.0f });
				const auto toHead = Normalized(head - s.shot.camera);
				const float apart = AngleDegrees(s.dir, toHead);
				if (apart > 0.01f) {
					const float dot = s.dir.x * toHead.x + s.dir.y * toHead.y + s.dir.z * toHead.z;
					const auto  side = Normalized(toHead - s.dir * dot);
					const float turn = std::min(s.shot.lensTurn, apart) * 0.01745329f;
					s.dir = Normalized(s.dir * std::cos(turn) + side * std::sin(turn));
					logger::info("aim turned {:.1f} deg toward her head, as she did (her head was {:.1f} deg off the aim)", turn * 57.29578f, apart);
				}
			}
			s.savedFov = camera->GetRuntimeData2().worldFOV;
			s.fovSetting = s.shot.fov;

			if (config.hideProps) {
				if (const auto root = RE::Main::WorldRootNode()) {
					for (const auto name : kPropNodes) {
						if (auto prop = root->GetObjectByName(RE::BSFixedString(name.data())); prop && !prop->GetAppCulled()) {
							prop->SetAppCulled(true);
							s.hiddenProps.emplace_back(prop);
						}
					}
				}
				if (config.debug) {
					logger::info("props hidden: {}", s.hiddenProps.size());
				}
			}

			camera->ToggleFreeCameraMode(false);
			if (config.hideHud && ui->IsShowingMenus()) {
				ui->ShowMenus(false);
				s.hidMenus = true;
			}

			if (config.rotationConvention >= 0) {
				g_convention = config.rotationConvention;
			}
			s.phase = g_convention >= 0 ? Phase::kSettle : Phase::kCalibrate;
			g_active = true;

			if (const auto free = FreeCamera()) {
				Place(free, g_convention >= 0 ? g_convention : 0);
			}
			logger::info("selfie {}: camera placed, fov {:.0f} (was {:.0f}), {}", s.shot.pose, s.shot.fov, s.savedFov,
				s.phase == Phase::kCalibrate ? "working out the camera layout first" : "waiting for the frame to settle");
		}
	}

	void Queue(Shot a_shot)
	{
		if (const auto tasks = SKSE::GetTaskInterface()) {
			tasks->AddTask([shot = std::move(a_shot)]() mutable { Begin(std::move(shot)); });
		}
	}

	void OnFrame()
	{
		if (g_active && !g_tickQueued.exchange(true)) {
			if (const auto tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask(Tick);
			} else {
				g_tickQueued = false;
			}
		}
	}
}
