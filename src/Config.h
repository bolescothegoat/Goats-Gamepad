#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace GG
{
	// what one physical button does. Action strings: "" nothing, a vanilla user event name (Sneak...), or "@btn:L3" = send that button to other mods
	struct Binding
	{
		std::uint32_t button{ 0 };
		std::string   tap, dbl, hold;     // plain press
		std::string   mtap, mdbl;         // while the modifier button is held
	};

	struct Settings
	{
		bool enabled{ true };
		bool safetySwitch{ true };  // hold Start + Back 3 s to switch the mod off / on
		std::uint32_t modifier{ 0x0100 };  // the one button that turns into a modifier when held (0 = none)
		int  holdMs{ 350 };
		int  doubleMs{ 280 };
		bool passUnmapped{ true };  // modifier held + a button with no rule: the button works normally
		bool sprintHold{ true };  // sprint is hold-to-sprint: hide Double/Hold next to Sprint (toggle-sprint users turn off)
		bool earlyHook{ true };  // catch the pad before other mods' own input hooks (falls back to a listener if the hook cannot be placed)
		bool spareCode{ true };  // vanilla actions are sent on a spare button code so button-watching mods (TDM, Dodge) never see them
	bool verbose{ false };  // off by default; the Options page has a Debug section to turn it on
		std::vector<Binding> bindings;
	};

	struct ActionInfo { const char* event; const char* label; };

	Settings&                       S();
	const std::vector<ActionInfo>&  Actions();
	std::string                     ButtonName(std::uint32_t id);
	std::uint32_t                   ButtonFromName(const std::string& n);
	const std::vector<std::uint32_t>& AllButtons();
	void                            LoadConfig();
	void                            SaveConfig();
}
