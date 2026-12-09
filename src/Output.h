#pragma once

#include "Capture.h"

namespace Mal0SC::Output
{
	struct Meta
	{
		std::string pose;
		std::string idea;
		float       tiltDegrees = 0.0f;  // her Dutch angle (0 = level)
	};

	// Main thread: names the files, reads the game's date and place, then writes everything
	// Mal0's own picture code writes, on a worker thread:
	//   - the picture as a PNG: in the game folder under the game's screenshot name and its next
	//     number (or sOutputFolder), falling back to My Games\...\Mal0 if the game folder is not
	//     writable;
	//   - My Games\...\Mal0\thumbs\<name>.png, 320 x 180;
	//   - Data\textures\Mal0\Selfies\<name>.dds, 1280 x 720, uncompressed - her loading screens;
	//   - one line in My Games\...\Mal0\selfies.json, the list her loading screens read.
	void Write(Capture::Image a_image, Meta a_meta);
}
