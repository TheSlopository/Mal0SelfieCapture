#include "Selfie.h"

#include "Capture.h"
#include "Config.h"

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
			std::filesystem::path file;
			float        savedFov = 0.0f;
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

		// Mal0 logs the camera's spot and its distance to the point it looks at, not the point.
		// Her aim points sit on (or near) her own vertical axis, so that point is where a sphere of
		// that radius round the camera meets her axis; of the two answers, the one nearer her middle.
		RE::NiPoint3 SolveAim(const Shot& a_shot, RE::Actor* a_mal0)
		{
			const auto feet = a_mal0->GetPosition();
			float      headZ = feet.z + 120.0f;
			if (const auto root = a_mal0->Get3D()) {
				if (const auto head = root->GetObjectByName(RE::BSFixedString(kHeadNode.data()))) {
					headZ = head->world.translate.z;
				}
			}
			const float middle = feet.z + 0.55f * (headZ - feet.z);

			const float dx = a_shot.camera.x - feet.x;
			const float dy = a_shot.camera.y - feet.y;
			const float across = std::sqrt(dx * dx + dy * dy);
			const float d = a_shot.aimDistance;

			RE::NiPoint3 aim{ feet.x, feet.y, middle };
			if (d > across) {
				const float up = std::sqrt(d * d - across * across);
				const float low = a_shot.camera.z - up;
				const float high = a_shot.camera.z + up;
				aim.z = std::abs(low - middle) <= std::abs(high - middle) ? low : high;
			}
			logger::info("aim: her feet ({:.0f}, {:.0f}, {:.0f}), head {:.0f}; the camera {:.0f} across, {:.0f} from its aim -> aim height {:.0f} ({:.0f} above her feet)",
				feet.x, feet.y, feet.z, headZ, across, d, aim.z, aim.z - feet.z);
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
				camera->GetRuntimeData2().worldFOV = g_state.shot.fov;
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

		std::filesystem::path PictureFile(const std::string& a_pose)
		{
			std::time_t now = std::time(nullptr);
			std::tm     local{};
			localtime_s(&local, &now);
			char stamp[32]{};
			std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);

			std::string pose;
			for (char c : a_pose) {
				pose += std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' ? c : '_';
			}
			return Config::Get().outputDir / std::format("Mal0_{}_{}.png", stamp, pose);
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
				logger::info("selfie {} saved: {} ({} frames)", g_state.shot.pose, g_state.file.string(), g_state.ticks);
				if (Config::Get().notify) {
					RE::SendHUDMessage::ShowHUDMessage("Mal0's selfie saved");
				}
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
				Place(free, g_convention);
				if (s.phaseTicks >= Config::Get().settleFrames) {
					if (Config::Get().debug) {
						logger::info("before the picture: the view is {:.1f} deg off the aim", MeasureError());
					}
					Capture::Request(s.file);
					s.phase = Phase::kWait;
					s.phaseTicks = 0;
				}
				return;
			case Phase::kWait:
				{
					Place(free, g_convention);
					const auto r = Capture::Poll();
					if (r == Capture::Result::kOk) {
						return Finish(true, {});
					}
					if (r == Capture::Result::kFailed) {
						return Finish(false, "the picture could not be written (see above)");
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
			s.file = PictureFile(s.shot.pose);
			s.savedFov = camera->GetRuntimeData2().worldFOV;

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
