#include "Config.h"

#include <toml++/toml.hpp>
#include <filesystem>
#include <fstream>
#include "PCH.h"

namespace GG
{
	namespace
	{
		constexpr const char* kPath = "Data/SKSE/Plugins/GoatsGamepad.toml";
		struct Btn { const char* name; std::uint32_t id; };
		constexpr Btn kButtons[] = {
			{ "DPadUp", 0x0001 }, { "DPadDown", 0x0002 }, { "DPadLeft", 0x0004 }, { "DPadRight", 0x0008 },
			{ "Start", 0x0010 }, { "Back", 0x0020 }, { "L3", 0x0040 }, { "R3", 0x0080 },
			{ "LB", 0x0100 }, { "RB", 0x0200 }, { "A", 0x1000 }, { "B", 0x2000 }, { "X", 0x4000 }, { "Y", 0x8000 },
			{ "LT", 0x0009 }, { "RT", 0x000A }
		};
		// vanilla user events (the names the game's control map hands to its handlers in gameplay)
		const std::vector<ActionInfo> kActions = {
			{ "Activate", "Activate / interact" }, { "Ready Weapon", "Ready / sheathe weapon" }, { "Jump", "Jump" },
			{ "Sneak", "Sneak" }, { "Sprint", "Sprint" }, { "Shout", "Shout / power" },
			{ "Left Attack/Block", "Left hand attack / block" }, { "Right Attack/Block", "Right hand attack / block" },
			{ "Toggle Always Run", "Toggle always run" }, { "Auto-Move", "Auto-move" }, { "Wait", "Wait" },
			{ "Toggle POV", "Toggle first / third person" }, { "Favorites", "Favorites menu" }, { "Tween Menu", "Tween menu" },
			{ "Journal", "Journal" }, { "Quick Inventory", "Inventory" }, { "Quick Magic", "Magic" }, { "Quick Stats", "Skills" }, { "Quick Map", "Map" },
			{ "Quicksave", "Quick save" }, { "Quickload", "Quick load" }, { "Pause", "Pause menu" },
			{ "Hotkey1", "Favorite hotkey 1" }, { "Hotkey2", "Favorite hotkey 2" }, { "Hotkey3", "Favorite hotkey 3" }, { "Hotkey4", "Favorite hotkey 4" },
			{ "Hotkey5", "Favorite hotkey 5" }, { "Hotkey6", "Favorite hotkey 6" }, { "Hotkey7", "Favorite hotkey 7" }, { "Hotkey8", "Favorite hotkey 8" },
		};
		Settings g_s;

	}

	std::uint32_t ButtonFromName(const std::string& n)
	{
		for (auto& b : kButtons) {
			if (_stricmp(b.name, n.c_str()) == 0) return b.id;
		}
		return 0;
	}

	const std::vector<std::uint32_t>& AllButtons()
	{
		static std::vector<std::uint32_t> v = []() { std::vector<std::uint32_t> r; for (auto& b : kButtons) r.push_back(b.id); return r; }();
		return v;
	}

	Settings&                      S() { return g_s; }
	const std::vector<ActionInfo>& Actions() { return kActions; }

	std::string ButtonName(std::uint32_t id)
	{
		for (auto& b : kButtons) {
			if (b.id == id) return b.name;
		}
		return id ? std::format("pad?{:#x}", id) : "none";
	}

	void SaveConfig()
	{
		toml::table t;
		t.insert("General", toml::table{ { "Enabled", g_s.enabled }, { "SafetySwitch", g_s.safetySwitch }, { "Modifier", g_s.modifier ? ButtonName(g_s.modifier) : std::string{} }, { "HoldMs", g_s.holdMs },
			{ "DoubleTapMs", g_s.doubleMs }, { "PassUnmapped", g_s.passUnmapped }, { "EarlyHook", g_s.earlyHook }, { "SpareCode", g_s.spareCode }, { "SprintIsHold", g_s.sprintHold }, { "Verbose", g_s.verbose } });
		toml::array arr;
		for (auto& b : g_s.bindings) {
			arr.push_back(toml::table{ { "Button", ButtonName(b.button) }, { "Tap", b.tap }, { "Double", b.dbl }, { "Hold", b.hold },
				{ "ModTap", b.mtap }, { "ModDouble", b.mdbl } });
		}
		t.insert("Binding", std::move(arr));
		std::filesystem::create_directories(std::filesystem::path(kPath).parent_path());
		std::ofstream f(kPath);
		f << "# Goat's Gamepad - the in-game page (SKSE Menu Framework > Goat's Gamepad) edits this file for you.\n"
			 "# Modifier = the one button that becomes a modifier while HELD (a quick tap still does its own Tap action).\n"
			 "# Each [[Binding]] is one button: Tap / Double / Hold (plain press) and ModTap / ModDouble (while the modifier is held).\n"
			 "# Values: a vanilla user event (Sneak, Jump, Sprint, Ready Weapon ...), or \"@btn:L3\" = press that button for the mods that use it (they read buttons, not game actions).\n"
			 "# Buttons: DPadUp DPadDown DPadLeft DPadRight Start Back L3 R3 LB RB A B X Y LT RT.\n";
		f << t;
	}

	void LoadConfig()
	{
		g_s = Settings{};
		if (!std::filesystem::exists(kPath)) {
			g_s.bindings.push_back({ 0x0100, "Sneak", "", "", "", "" });  // LB: tap = sneak, hold = modifier
			SaveConfig();
			logger::info("config: wrote a default {}", kPath);
			return;
		}
		try {
			auto t = toml::parse_file(kPath);
			bool old = true;
			if (auto* g = t["General"].as_table()) {
				g_s.enabled = (*g)["Enabled"].value_or(true);
				g_s.safetySwitch = (*g)["SafetySwitch"].value_or(true);
				old = !g->contains("Modifier");
				g_s.modifier = ButtonFromName((*g)["Modifier"].value_or(std::string("LB")));
				g_s.holdMs = (*g)["HoldMs"].value_or(350);
				g_s.doubleMs = (*g)["DoubleTapMs"].value_or(280);
				g_s.passUnmapped = (*g)["PassUnmapped"].value_or(true);
				g_s.spareCode = (*g)["SpareCode"].value_or(true);
				g_s.earlyHook = (*g)["EarlyHook"].value_or(true);
				g_s.sprintHold = (*g)["SprintIsHold"].value_or(true);
				g_s.verbose = (*g)["Verbose"].value_or(false);
			}
			auto get = [&](std::uint32_t btn) -> Binding& {
				for (auto& x : g_s.bindings) if (x.button == btn) return x;
				g_s.bindings.push_back({ btn, "", "", "", "", "" });
				return g_s.bindings.back();
			};
			if (auto* a = t["Binding"].as_array()) {
				for (auto& e : *a) {
					auto* b = e.as_table();
					if (!b) continue;
					const auto btn = ButtonFromName((*b)["Button"].value_or(std::string{}));
					if (!btn) continue;
					auto& x = get(btn);
					if (old) {  // 0.1.0 file: per-rule modifier
						const auto m = ButtonFromName((*b)["Modifier"].value_or(std::string{}));
						auto tap = (*b)["Tap"].value_or(std::string{}), dbl = (*b)["Double"].value_or(std::string{}), hold = (*b)["Hold"].value_or(std::string{});
						if (hold == "@mod") { g_s.modifier = btn; hold.clear(); }
						if (m) { x.mtap = tap; x.mdbl = dbl; } else { x.tap = tap; x.dbl = dbl; x.hold = hold; }
					} else {
						x.tap = (*b)["Tap"].value_or(std::string{});
						x.dbl = (*b)["Double"].value_or(std::string{});
						x.hold = (*b)["Hold"].value_or(std::string{});
						x.mtap = (*b)["ModTap"].value_or(std::string{});
						x.mdbl = (*b)["ModDouble"].value_or(std::string{});
					}
				}
			}
			logger::info("config: modifier {}, {} button rule(s), hold {} ms, double-tap {} ms{}", ButtonName(g_s.modifier), g_s.bindings.size(), g_s.holdMs, g_s.doubleMs, old ? " (migrated from the 0.1.0 file)" : "");
			if (old) SaveConfig();
		} catch (const std::exception& e) {
			logger::error("config: {} could not be read: {}", kPath, e.what());
		}
	}
}
