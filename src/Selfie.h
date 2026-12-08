#pragma once

namespace Mal0SC::Selfie
{
	// What Mal0's log says about the moment her pose has settled and the picture is due.
	struct Shot
	{
		std::string  pose;
		RE::NiPoint3 camera;    // her camera's spot (world units)
		float        aimDistance = 0.0f;  // its distance to the point it looks at
		float        fov = 30.0f;         // the lens, as the console's fov number
		float        acrossDegrees = 0.0f;  // the width of her picture, in degrees
		bool         closeUp = false;       // a close-up (her table's "close" line)
	};

	// Any thread: a picture is due now. Runs on the game's main thread.
	void Queue(Shot a_shot);

	// Once per presented frame (from the Present hook).
	void OnFrame();
}
