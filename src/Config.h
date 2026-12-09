#pragma once

namespace Mal0SC
{
	struct Config
	{
		bool                  enabled = true;
		bool                  skipOnSupportedGame = true;  // on 1.6.1170 Mal0 takes the picture herself
		std::filesystem::path logFile;                     // Mal0's own log (SKSE\Mal0.log)
		std::filesystem::path outputDir;                   // where the pictures go (empty = the game folder, as Mal0 does)
		bool                  loadingScreens = true;       // also the thumb, loading-screen texture and selfies.json line
		float                 tiltDirection = 1.0f;        // 1 or -1: which way her "tilted +N deg" turns the picture
		int                   settleFrames = 6;            // frames between placing the camera and the picture
		bool                  hideHud = true;
		bool                  hideProps = true;            // her floating camera / screen props
		bool                  notify = true;
		int                   pollMs = 20;
		float                 forwardNudge = 0.0f;         // units the camera moves toward her aim point
		int                   rotationConvention = 0;      // free-camera angle layout; -1 = work it out at the first selfie
		bool                  debug = false;

		static Config& Get();
		void           Load();

		// Mal0's own switches (SKSE\Plugins\Mal0Menu.ini, [Selfie]), read fresh each time: she
		// changes them from her menu.
		struct Mal0Settings
		{
			bool savePictures = true;
			bool toast = true;
		};
		static Mal0Settings ReadMal0Settings();
	};
}
