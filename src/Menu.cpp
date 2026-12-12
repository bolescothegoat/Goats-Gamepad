#include "Menu.h"

#include "Capture.h"
#include "Config.h"
#include "Core.h"

#include "SKSEMenuFramework.h"

namespace G = ImGuiMCP;

namespace GG::Menu
{
	namespace
	{
		constexpr char chr_q = 34;
		std::string g_note, g_waitingRow;
		bool        g_noteBad{ false };

		void Tip(const char* t) { if (t && *t && G::IsItemHovered()) G::SetTooltip("%s", t); }

		Binding* FindB(std::uint32_t btn)
		{
			for (auto& b : S().bindings) if (b.button == btn) return &b;
			return nullptr;
		}

		void Poll()
		{
			if (!Capture::Row().empty()) g_waitingRow = Capture::Row();
			int v = 0;
			if (Capture::Poll(v) && !g_waitingRow.empty()) {
				auto&      s = S();
				const auto colon = g_waitingRow.find(':');
				const auto kind = g_waitingRow.substr(0, colon);
				const auto id = static_cast<std::uint32_t>(v);
				g_noteBad = false;
				if (kind == "modifier") {
					s.modifier = id;
					g_note = std::format("The modifier is now {}: hold it and it turns the other buttons into their 'with modifier' actions. A quick tap still does its own Tap action.", ButtonName(id));
					SaveConfig();
				} else {
					const auto idx = static_cast<std::size_t>(std::atoi(g_waitingRow.c_str() + colon + 1));
					if (idx < s.bindings.size()) {
						if (auto* o = FindB(id); o && o != &s.bindings[idx]) {
							g_note = std::format("{} already has its own rule below.", ButtonName(id));
							g_noteBad = true;
						} else {
							s.bindings[idx].button = id;
							g_note = std::format("Rule moved to {}.", ButtonName(id));
							SaveConfig();
						}
					}
				}
				g_waitingRow.clear();
			}
		}

		// one dropdown: (nothing), every vanilla action, then "send a button to other mods"
		bool SlotCombo(const char* id, std::string& value, bool noSprint = false)
		{
			auto&       acts = Actions();
			std::string cur = "Empty";
			if (value == "@none") cur = "Disabled";
			else if (value.rfind("@btn:", 0) == 0) cur = "Mods that use " + std::string(1, chr_q) + value.substr(5) + std::string(1, chr_q);
			else if (!value.empty()) { cur = value; for (auto& a : acts) if (value == a.event) cur = a.label; }
			bool changed = false;
			G::SetNextItemWidth(200.0f);
			if (G::BeginCombo(id, cur.c_str())) {
				if (G::Selectable("Empty", value.empty())) { value.clear(); changed = true; }
				if (G::IsItemHovered()) G::SetTooltip("%s", "Empty: no action here. A button with no rules at all does what the game normally does with it.");
				if (G::Selectable("Disabled", value == "@none")) { value = "@none"; changed = true; }
				if (G::IsItemHovered()) G::SetTooltip("%s", "Disabled: the button does nothing - not in the game, and not for other mods either. If another mod reads this button (Dodge, TDM...), pick 'Mods that use' the button instead: it removes only the game's own action.");
				for (auto& a : acts) {
					if (noSprint && std::string_view(a.event) == "Sprint") continue;
					if (G::Selectable(a.label, value == a.event)) { value = a.event; changed = true; }
				}
				G::Separator();
				G::TextDisabled("Press a button for mods that use it (TDM lock-on...):");
				for (auto btn : AllButtons()) {
					const std::string v = "@btn:" + ButtonName(btn);
					const std::string label = "Mods that use " + std::string(1, chr_q) + ButtonName(btn) + std::string(1, chr_q);
					if (G::Selectable(label.c_str(), value == v)) { value = v; changed = true; }
				}
				G::EndCombo();
			}
			return changed;
		}

		void __stdcall PageBindings()
		{
			Poll();
			auto& s = S();
			bool  changed = false;
			if (!g_note.empty()) G::TextColored(g_noteBad ? G::ImVec4{ 1, 0.4f, 0.4f, 1 } : G::ImVec4{ 0.45f, 0.9f, 0.45f, 1 }, "%s", g_note.c_str());

			G::SeparatorText("Modifier button (reacts to a HOLD only)");
			const bool waitingMod = Capture::Row() == "modifier";
			G::TextColored({ 1, 0.85f, 0.4f, 1 }, "%s", waitingMod ? "press a button..." : (s.modifier ? ButtonName(s.modifier).c_str() : "none"));
			G::SameLine();
			if (G::Button("Set##modifier")) Capture::Begin("modifier", Capture::Kind::PadButton);
			G::SameLine();
			if (G::Button("Clear##modifier")) { s.modifier = 0; changed = true; }
			G::TextWrapped("Hold this button and the other buttons use their 'With modifier' actions. If you only tap it, it does its own Tap / Double action (below) - "
						   "the modifier button can have a rule too, but no Hold action: its hold is the modifier.");

			G::SeparatorText("Buttons");
			int del = -1;
			for (std::size_t i = 0; i < s.bindings.size(); ++i) {
				auto& b = s.bindings[i];
				const bool isMod = s.modifier && b.button == s.modifier;
				G::PushID(static_cast<int>(i));
				const bool waiting = Capture::Row() == std::format("btn:{}", i);
				G::Separator();
				G::TextColored({ 1, 0.85f, 0.4f, 1 }, "%s%s", waiting ? "press a button..." : ButtonName(b.button).c_str(), isMod ? "   (the modifier)" : "");
				G::SameLine();
				if (G::Button("Change button")) Capture::Begin(std::format("btn:{}", i), Capture::Kind::PadButton);
				G::SameLine();
				if (G::Button("Delete")) del = static_cast<int>(i);
				G::Text("Press:         Tap"); G::SameLine(); changed |= SlotCombo("##tap", b.tap);
				// Sprint needs a genuine held button: a Double or Hold on the same button would break it, so those slots are hidden
				const bool sprintTap  = S().sprintHold && b.tap == "Sprint";
				const bool sprintMTap = S().sprintHold && b.mtap == "Sprint";
				if (sprintTap && (!b.dbl.empty() || !b.hold.empty())) { b.dbl.clear(); b.hold.clear(); changed = true; }
				if (sprintMTap && !b.mdbl.empty()) { b.mdbl.clear(); changed = true; }
				if (!sprintTap) { G::SameLine(); G::Text("Double"); G::SameLine(); changed |= SlotCombo("##dbl", b.dbl, S().sprintHold); }
				if (!isMod && !sprintTap) { G::SameLine(); G::Text("Hold"); G::SameLine(); changed |= SlotCombo("##hold", b.hold, S().sprintHold); }
				if (!isMod) {
					G::Text("With modifier: Tap"); G::SameLine(); changed |= SlotCombo("##mtap", b.mtap);
					if (!sprintMTap) { G::SameLine(); G::Text("Double"); G::SameLine(); changed |= SlotCombo("##mdbl", b.mdbl, S().sprintHold); }
				}
				if (sprintTap || sprintMTap) { G::SameLine(); G::TextDisabled("(Sprint is hold-to-sprint: no Double/Hold here)"); }
				G::PopID();
			}
			if (del >= 0) { s.bindings.erase(s.bindings.begin() + del); changed = true; }
			G::Separator();
			if (G::Button("Add a button")) {
				for (auto btn : AllButtons()) {
					if (!FindB(btn) && btn != s.modifier) { s.bindings.push_back({ btn, "", "", "", "", "" }); changed = true; break; }
				}
			}
			G::TextWrapped("A button with only a Tap action is a plain remap: it acts at once and stays held while you hold it. Add a Double action and the Tap waits a moment to see "
						   "if a second press follows. Buttons with no rule do what they always did: to switch a button off (for example RB after moving Shout to a double tap), set its Tap to 'Disabled'. If a mod also reads that button, use 'Mods that use' it instead - Disabled hides the button from mods as well. Works in normal gameplay only (menus, dialogue, loading and OStim scenes get the normal pad).");
			if (changed) SaveConfig();
		}

		void __stdcall PageOptions()
		{
			Poll();
			auto& s = S();
			bool  changed = false;
			changed |= G::Checkbox("Goat's Gamepad on", &s.enabled);
			changed |= G::SliderInt("Hold time (ms)", &s.holdMs, 150, 1500);
			Tip("How long a button must be held before it counts as a hold (and not a tap).");
			changed |= G::SliderInt("Double-tap window (ms)", &s.doubleMs, 120, 800);
			Tip("Second press within this time = double tap. A rule with a double-tap action fires its Tap action this long after you let go.");
			changed |= G::Checkbox("Buttons without a rule still work while a modifier is held", &s.passUnmapped);
			Tip("Off = holding a modifier silences every button that has no 'modifier + button' rule.");
			changed |= G::Checkbox("My sprint is hold-to-sprint", &s.sprintHold);
			Tip("On (default) = a button whose Tap is Sprint gets no Double or Hold action, because those make sprint stutter or stop when you hold the button. Turn off if you use toggle-sprint: then Double and Hold are allowed next to Sprint.");
			changed |= G::Checkbox("Vanilla actions use a spare button code", &s.spareCode);
			Tip("On = the actions Goat's Gamepad sends to the game carry no real button, so mods that watch buttons (TDM, Dodge) only react to the real press or to a 'Mods that use' rule. Turn off only if a vanilla action stops working.");
			G::Spacing();
			changed |= G::Checkbox("Safety switch (hold Start + Back)", &s.safetySwitch);
			Tip("On = holding Start + Back together for 3 seconds switches Goat's Gamepad off, and again switches it back on. Untick to remove the switch.");
			G::Spacing();
			G::SeparatorText("Debug");
			changed |= G::Checkbox("Log every action", &s.verbose);
			Tip("Writes every button press and the action it became to GoatsGamepad.log (Documents/My Games/Skyrim Special Edition/SKSE).");
			if (changed) SaveConfig();
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			logger::info("SKSE Menu Framework is not installed: no in-game menu. Settings come from GoatsGamepad.toml.");
			return;
		}
		SKSEMenuFramework::SetSection("Goat's Gamepad");
		SKSEMenuFramework::AddSectionItem("Bindings", PageBindings);
		SKSEMenuFramework::AddSectionItem("Options", PageOptions);
		logger::info("menu: pages registered");
	}
}
