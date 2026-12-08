#pragma once

namespace Mal0SC
{
	struct Config
	{
		bool                  enabled = true;
		bool                  skipOnSupportedGame = true;  // on 1.6.1170 Mal0 takes the picture herself
		std::filesystem::path logFile;                     // Mal0's own log (SKSE\Mal0.log)
		std::filesystem::path outputDir;                   // where the pictures go
		int                   settleFrames = 6;            // frames between placing the camera and the picture
		bool                  hideHud = true;
		bool                  hideProps = true;            // her floating camera / screen props
		bool                  notify = true;
		int                   pollMs = 20;
		float                 forwardNudge = 0.0f;         // units the camera moves toward her aim point
		int                   rotationConvention = -1;     // -1 = work it out at the first selfie
		bool                  debug = false;

		static Config& Get();
		void           Load();
	};
}
