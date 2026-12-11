#pragma once

// "Press a key / button" capture for the settings page. Polled from the page every frame: while a menu window is open the
// game's own input events are not reliable, so this looks at the keyboard and the gamepad itself.
namespace GG::Capture
{
	enum class Kind
	{
		None,
		AnyKey,     // a keyboard key OR a gamepad button -> an SKSE key code (1..255 keyboard, 266..281 gamepad), what OStim's MCM stores
		PadCode,    // a gamepad button only -> an SKSE key code (266..281), what OStim stores
		KeyOnly,    // a keyboard key only -> its scan code (1..255)
		PadButton,  // a gamepad button only -> our pad id (XInput mask, LT = 9, RT = 10), what combos and the modifier use
	};

	// The capture is sampled by its own small thread, so it finishes even when the menu stops drawing the page (LB / RB move the menu's
	// window focus). The page only collects the result with Poll().
	void               Begin(const std::string& row, Kind kind);
	void               Cancel();
	const std::string& Row();  // which row is waiting ("" = none)
	Kind               CurrentKind();

	// true once, when the waiting row got its value
	bool Poll(int& outValue);

	bool Waiting();       // a capture is waiting for a press right now (thread-safe; the input sink keeps that press from the game)
	bool JustFinished();  // a capture ended in the last 0.4 s (the menu may still be reacting to that same press)
}
