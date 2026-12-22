#include "Capture.h"
#include "Config.h"
#include "Log.h"
#include "LogWatcher.h"
#include "Selfie.h"

namespace Mal0SC
{
	namespace
	{
		void OnDataLoaded()
		{
			const auto& config = Config::Get();
			if (!config.enabled) {
				logger::info("off (bEnabled = false)");
				return;
			}

			const auto version = REL::Module::get().version();
			if (config.skipOnSupportedGame && version == REL::Version(1, 6, 1170, 0)) {
				logger::info("game {}: Mal0 takes her pictures herself on this version - nothing to do", version.string());
				return;
			}

			const auto window = RE::BSGraphics::Renderer::GetCurrentRenderWindow();
			void*      swapChain = window ? reinterpret_cast<void*>(window->swapChain) : nullptr;
			if (!Capture::Install(swapChain, &Selfie::OnFrame)) {
				logger::error("no picture hook: the plugin stays off");
				return;
			}
			LogWatcher::Start();
		}

		void OnMessage(SKSE::MessagingInterface::Message* a_msg)
		{
			if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
				OnDataLoaded();
			}
		}
	}
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, { .log = false });
	Mal0SC::Log::Open();

	logger::info("Mal0SelfieCapture {} ({}) on game {}", MAL0SC_VERSION, MAL0SC_BUILD, REL::Module::get().version().string());
	Mal0SC::Config::Get().Load();

	const auto messaging = SKSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(Mal0SC::OnMessage)) {
		logger::critical("Could not register for SKSE messages");
		return false;
	}
	return true;
}
