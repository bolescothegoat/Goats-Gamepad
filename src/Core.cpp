#include "Core.h"
#include <Windows.h>

#include "Capture.h"
#include "Config.h"
#include "SKSEMenuFramework.h"

#include <atomic>
#include <map>
#include <mutex>
#include <set>

// Goat's Gamepad core. Sits first in the game's input listener list. For every gamepad button that has a rule:
//   - plain remap (only Tap set): the button becomes that vanilla action at once and keeps being held while you hold it
//   - Tap / Double / Hold: the real press is swallowed, then decided on release / second press / hold time and the vanilla action is sent
//     as a synthetic press with that action's user event name
//   - Hold = "@mod": holding the button makes it a modifier; other buttons then use their "modifier + button" rules.
//     Pressing another button while it is still undecided counts as a hold straight away, so combos feel instant.
// Only active in normal gameplay: menus, loading, dialogue, console and OStim scenes get the untouched pad.

namespace GG::Core
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		thread_local bool g_injecting = false;
		bool              g_off = false;  // panic

		struct Press
		{
			std::uint32_t     button{ 0 };
			std::string       tap, dbl, hold;   // resolved for this press (plain or with-modifier slots)
			bool              isMod{ false };    // this is the modifier button
			Clock::time_point t0;
			bool              plain{ false };    // remap mode: the action went down with the button
			bool              passed{ false };   // swallowed only to keep silence (no rule)
			bool              promoted{ false }; // the modifier button became a modifier
			bool              holdFired{ false };
			bool              dblFired{ false };
			bool              heldSent{ false };
			bool              rewrite{ false };  // a held action: the real button's own events are renamed (action + spare code) and passed on, so the engine times the hold
			std::string       sentName;
			std::uint32_t     sentCode{ 0 };
		};
		std::map<std::uint32_t, Press>               g_press;
		bool                                         g_modHeld = false;
		std::map<std::uint32_t, Clock::time_point>   g_lastTap;
		struct PendingTap { Clock::time_point due; std::string action; std::uint32_t phys; };
		std::map<std::uint32_t, PendingTap>          g_pendingTap;
		struct Pulse { Clock::time_point due; std::string name; std::uint32_t code; };
		std::vector<Pulse>                           g_pulses;
		// safety switch: Start / Back count only while the game keeps reporting them as held, so a release that never
		// arrives (a menu opening or closing) cannot leave a button "held" for good
		struct PanicKey { Clock::time_point since, seen; };
		std::map<std::uint32_t, PanicKey>            g_panic;
		bool                                         g_panicFired = false;  // one switch per hold: let go before it can flip again
		constexpr auto                               kPanicStale = std::chrono::milliseconds(500);

		bool Ready()
		{
			auto& s = S();
			if (!s.enabled || g_off || Capture::Waiting() || Capture::JustFinished()) return false;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc || !pc->Is3DLoaded()) return false;
			// the SKSE Menu Framework window does not pause the game, but it is a menu: the pad belongs to it, untouched
			if (auto* w = SKSEMenuFramework::GetMainWindow(); w && w->IsOpen) return false;
			auto* ui = RE::UI::GetSingleton();
			if (!ui || ui->GameIsPaused()) return false;
			for (std::string_view m : { std::string_view(RE::Console::MENU_NAME), std::string_view(RE::DialogueMenu::MENU_NAME), std::string_view(RE::LoadingMenu::MENU_NAME), std::string_view("OstimSceneMenu") }) {
				if (ui->IsMenuOpen(m)) return false;
			}
			return true;
		}

		struct Queued { std::string name; std::uint32_t code; bool down; float held; bool stillHeld; Clock::time_point t; };
		std::mutex          g_qm;
		std::vector<Queued> g_queue;
		std::atomic<bool>   g_hooked{ false };

		RE::ButtonEvent* MakeEvent(const std::string& name, std::uint32_t code, bool down, float held, bool stillHeld)
		{
			return RE::ButtonEvent::Create(RE::INPUT_DEVICE::kGamepad, RE::BSFixedString(name.c_str()), code, down ? 1.0F : 0.0F, (down && !stillHeld) ? 0.0F : held);
		}

		void SendDirect(const std::string& name, std::uint32_t code, bool down, float held, bool stillHeld)
		{
			auto* idm = RE::BSInputDeviceManager::GetSingleton();
			if (!idm) return;
			auto* ev = MakeEvent(name, code, down, held, stillHeld);
			if (!ev) return;
			RE::InputEvent* head = ev;
			g_injecting = true;
			idm->SendEvent(&head);
			g_injecting = false;
			RE::free(ev);
		}

		// With the early hook, our synthetic presses ride in the same event list the other mods' hooks read (so a "Mods that use L3" press reaches
		// them); without it they are sent straight to the listeners.
		void Send(const std::string& name, std::uint32_t code, bool down, float held, bool stillHeld = false)
		{
			if (g_hooked) {
				std::lock_guard lk(g_qm);
				g_queue.push_back({ name, code, down, held, stillHeld, Clock::now() });
				return;
			}
			auto* t = SKSE::GetTaskInterface();
			if (!t) return;
			t->AddTask([name, code, down, held, stillHeld]() { SendDirect(name, code, down, held, stillHeld); });
		}

		// "Sneak" -> that user event on the physical button's code; "@btn:L3" -> no event name, L3's code (mods that read buttons see it)
		bool Resolve(const std::string& action, std::uint32_t phys, std::string& name, std::uint32_t& code)
		{
			if (action.empty() || action == "@none") return false;  // "@none" = the button is switched off
			if (action.rfind("@btn:", 0) == 0) {
				name.clear();
				code = ButtonFromName(action.substr(5));
				return code != 0;
			}
			name = action;
			code = S().spareCode ? 0x0800u : phys;  // 0x0800 is no real pad button: the game reads the action name, other mods read codes
			return true;
		}

		void PulseAction(const std::string& action, std::uint32_t phys)
		{
			std::string name; std::uint32_t code{};
			if (!Resolve(action, phys, name, code)) return;
			Send(name, code, true, 0.0F);
			g_pulses.push_back({ Clock::now() + std::chrono::milliseconds(70), name, code });
			if (S().verbose) logger::info("  action '{}' (pulse)", action);
		}

		bool StartHeld(Press& p, const std::string& action, bool inject = true)
		{
			if (!Resolve(action, p.button, p.sentName, p.sentCode)) return false;
			p.heldSent = true;
			p.rewrite = true;
			if (inject) Send(p.sentName, p.sentCode, true, 0.0F);
			if (S().verbose) logger::info("  {} -> '{}' (held)", ButtonName(p.button), action);
			return true;
		}

		const Binding* Find(std::uint32_t button)
		{
			for (auto& b : S().bindings) if (b.button == button) return &b;
			return nullptr;
		}

		// the modifier becomes active: other mods (other input mods) get its press as a plain button event, the game gets nothing
		void Promote(Press& p)
		{
			if (p.promoted || !p.isMod) return;
			p.promoted = true;
			g_modHeld = true;
			Send("", p.button, true, 0.0F);
			if (S().verbose) logger::info("  MODIFIER {} held", ButtonName(p.button));
		}

		bool Handle(RE::ButtonEvent* b)
		{
			const std::uint32_t id = b->GetIDCode();
			const bool down = b->IsDown(), up = b->IsUp();
			if (S().verbose && (down || up)) {
				const char* nm = b->QUserEvent().c_str();
				logger::info("btn {} {} event='{}' ready={} mod={}", ButtonName(id), down ? "DOWN" : "UP", nm ? nm : "", Ready(), g_modHeld);
			}

			if (id == 0x10 || id == 0x20) {  // panic: Start + Back for 3 s
				if (b->IsPressed()) {
					const auto now = Clock::now();
					auto [k, fresh] = g_panic.try_emplace(id, PanicKey{ now, now });
					if (!fresh && (down || now - k->second.seen > kPanicStale)) k->second.since = now;
					k->second.seen = now;
				} else {
					g_panic.erase(id);
				}
			}

			// a brand new press while the old one is still on record: its release never arrived, so forget the old one
			if (down) {
				if (auto it = g_press.find(id); it != g_press.end()) {
					if (it->second.promoted) {
						g_modHeld = false;
						Send("", id, false, 0.1F);
					} else if (it->second.heldSent) {
						Send(it->second.sentName, it->second.sentCode, false, 0.1F);
					}
					g_press.erase(it);
				}
			}

			if (auto it = g_press.find(id); it != g_press.end()) {
				if (it->second.rewrite) {
					b->userEvent = RE::BSFixedString(it->second.sentName.c_str());
					b->idCode = it->second.sentCode;
					if (up) g_press.erase(it);
					return false;
				}
				if (!up) return !it->second.passed;  // rest of a swallowed press (a passed one flows on)
				Press p = it->second;
				g_press.erase(it);
				if (p.passed) return false;
				const float held = std::max(0.05F, std::chrono::duration<float>(Clock::now() - p.t0).count());
				const auto  ms = static_cast<int>(held * 1000.0F);
				if (p.promoted) {
					g_modHeld = false;
					Send("", id, false, held);
				} else if (p.plain || p.holdFired) {
					if (p.heldSent) Send(p.sentName, p.sentCode, false, held);
				} else if (p.dblFired) {
				} else if (ms < S().holdMs) {
					if (!p.dbl.empty()) {
						g_lastTap[id] = Clock::now();
						if (!p.tap.empty()) g_pendingTap[id] = { Clock::now() + std::chrono::milliseconds(S().doubleMs), p.tap, id };
					} else if (!p.tap.empty()) {
						PulseAction(p.tap, id);
					}
				}
				return true;
			}

			if (!down || !Ready()) return false;
			auto& s = S();
			const bool isMod = s.modifier && id == s.modifier;

			// a new press: an undecided modifier becomes a modifier now
			if (!isMod) {
				for (auto& [pid, p] : g_press) Promote(p);
			}

			const Binding* bind = Find(id);
			Press          p;
			p.button = id;
			p.t0 = Clock::now();
			p.isMod = isMod;
			const bool withMod = !isMod && g_modHeld;
			if (bind) {
				if (withMod) { p.tap = bind->mtap; p.dbl = bind->mdbl; }
				else { p.tap = bind->tap; p.dbl = bind->dbl; p.hold = isMod ? "" : bind->hold; }
			}
			if (!isMod && p.tap.empty() && p.dbl.empty() && p.hold.empty()) {
				if (withMod && !s.passUnmapped) { p.passed = false; g_press[id] = p; return true; }  // silence
				if (!withMod && bind && (!bind->mtap.empty() || !bind->mdbl.empty())) {
					// the button has a modifier rule but no plain rule: it keeps doing what the game does with it, but other mods (TDM...)
					// no longer see the plain press - only the modifier rule can send it to them
					const char* nm = b->QUserEvent().c_str();
					p.plain = true;
					p.heldSent = true;
					p.rewrite = true;
					p.sentName = nm ? nm : "";
					p.sentCode = s.spareCode ? 0x0800u : id;
					b->idCode = p.sentCode;
					g_press[id] = p;
					if (s.verbose) logger::info("  {} plain press keeps its own action '{}' (hidden from other mods)", ButtonName(id), p.sentName);
					return false;
				}
				return false;  // no rule: the button does what it always did
			}
			if (!isMod && !p.tap.empty() && p.dbl.empty() && p.hold.empty()) {
				p.plain = true;
				if (StartHeld(p, p.tap, false)) {  // the real down event itself becomes the action
					b->userEvent = RE::BSFixedString(p.sentName.c_str());
					b->idCode = p.sentCode;
					g_press[id] = p;
					return false;
				}
			} else if (!p.dbl.empty()) {
				if (auto lt = g_lastTap.find(id); lt != g_lastTap.end() && p.t0 - lt->second <= std::chrono::milliseconds(s.doubleMs)) {
					g_lastTap.erase(lt);
					g_pendingTap.erase(id);
					p.dblFired = true;
					PulseAction(p.dbl, id);
				}
			}
			g_press[id] = p;
			return true;
		}

		void ProcessList(RE::InputEvent* const* a_event)
		{
			if (!a_event || !*a_event || g_injecting) return;
			auto**          head = const_cast<RE::InputEvent**>(a_event);
			RE::InputEvent* prev = nullptr;
			for (auto* e = *head; e;) {
				auto* next = e->next;
				bool  remove = false;
				if (e->GetEventType() == RE::INPUT_EVENT_TYPE::kButton && e->GetDevice() == RE::INPUT_DEVICE::kGamepad) {
					if (auto* b = e->AsButtonEvent()) {
						if (Capture::Waiting() || Capture::JustFinished()) remove = true;
						else remove = Handle(b);
					}
				}
				if (remove) {
					if (prev) prev->next = next; else *head = next;
				} else {
					prev = e;
				}
				e = next;
			}
		}

		class Sink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				ProcessList(a_event);
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		Sink g_sink;

		// ---- early hook: the engine's "dispatch this frame's input events" call, the one other input mods (Orbit Menu, QuickLoot...) also wrap.
		// The mod that wraps it LAST runs first, so ours is placed a few seconds after everyone else's.
		using Dispatch_t = void (*)(RE::BSTEventSource<RE::InputEvent*>*, RE::InputEvent* const*);
		Dispatch_t        g_orig = nullptr;
		std::uintptr_t    g_site = 0;
		std::int32_t      g_siteRel = 0;

		void HookDispatch(RE::BSTEventSource<RE::InputEvent*>* a_src, RE::InputEvent* const* a_evns)
		{
			std::vector<RE::ButtonEvent*> added;
			RE::InputEvent*               localHead = nullptr;
			RE::InputEvent* const*        arg = a_evns;
			bool                          headWasEmpty = false;
			try {
				if (a_evns && *a_evns) ProcessList(a_evns);
				std::vector<Queued> q;
				{
					std::lock_guard lk(g_qm);
					q.swap(g_queue);
				}
				if (!q.empty()) {
					if (!arg) arg = &localHead;
					auto** head = const_cast<RE::InputEvent**>(arg);
					headWasEmpty = (*head == nullptr);
					RE::InputEvent* tail = *head;
					while (tail && tail->next) tail = tail->next;
					for (auto& e : q) {
						auto* ev = MakeEvent(e.name, e.code, e.down, e.held, e.stillHeld);
						if (!ev) continue;
						added.push_back(ev);
						if (tail) tail->next = ev; else *head = ev;
						tail = ev;
					}
				}
			} catch (...) {
				logger::error("hook: exception while preparing the event list - passing it on untouched");
			}
			g_orig(a_src, arg);
			if (!added.empty()) {
				// unlink our events if they are still in the list, then free them
				if (headWasEmpty && arg == a_evns) *const_cast<RE::InputEvent**>(arg) = nullptr;  // the engine's own list was empty: leave it that way
				else if (arg && *arg) {
					for (auto* e = *const_cast<RE::InputEvent**>(arg); e; e = e->next) {
						while (e->next && std::find(added.begin(), added.end(), static_cast<RE::ButtonEvent*>(e->next)) != added.end()) e->next = e->next->next;
					}
				}
				for (auto* ev : added) RE::free(ev);
			}
		}

		void InstallHook()
		{
			if (g_hooked) return;
			if (!S().earlyHook) { logger::info("hook: early hook is switched off in the config - using the listener"); return; }
			const auto addr = REL::RelocationID(67315, 68617).address() + 0x7B;
			const auto* p = reinterpret_cast<const std::uint8_t*>(addr);
			if (p[0] != 0xE8) { logger::warn("hook: the expected call is not at this address on this game version - using the listener instead"); return; }
			g_siteRel = *reinterpret_cast<const std::int32_t*>(p + 1);
			auto& tramp = SKSE::GetTrampoline();
			g_orig = reinterpret_cast<Dispatch_t>(tramp.write_call<5>(addr, reinterpret_cast<std::uintptr_t>(&HookDispatch)));
			if (!g_orig) { logger::error("hook: could not place the hook"); return; }
			g_site = addr;
			g_siteRel = *reinterpret_cast<const std::int32_t*>(p + 1);
			g_hooked = true;
			if (auto* idm = RE::BSInputDeviceManager::GetSingleton()) idm->RemoveEventSink(&g_sink);
			logger::info("hook: early input hook placed (this plugin now reads the pad before other mods' hooks installed earlier)");
		}

		// other mods (other input mods) also move themselves to the front of the listener list; the one that installs last wins. Take the front back.
		void EnsureFront()
		{
			if (g_hooked) return;
			auto* idm = RE::BSInputDeviceManager::GetSingleton();
			if (!idm) return;
			auto& source = *static_cast<RE::BSTEventSource<RE::InputEvent*>*>(idm);
			RE::BSSpinLockGuard guard(source.lock);
			auto& sinks = source.sinks;
			if (sinks.empty() || sinks.front() == &g_sink) return;
			auto it = std::find(sinks.begin(), sinks.end(), &g_sink);
			if (it == sinks.end()) return;
			std::rotate(sinks.begin(), it, it + 1);
			if (S().verbose) logger::info("core: another listener had taken the front of the input list - took it back");
		}

		// every ~30 ms on the main thread: pulse releases, hold times, tap windows, panic
		void Tick()
		{
			const auto now = Clock::now();
			if (g_hooked) {
				std::vector<Queued> old;
				{
					std::lock_guard lk(g_qm);
					auto split = std::stable_partition(g_queue.begin(), g_queue.end(), [&](const Queued& e) { return now - e.t <= std::chrono::milliseconds(40); });
					old.assign(split, g_queue.end());
					g_queue.erase(split, g_queue.end());
				}
				for (auto& e : old) SendDirect(e.name, e.code, e.down, e.held, e.stillHeld);  // no input frame came by in time
				static auto lastWatch = now;
				if (S().verbose && now - lastWatch > std::chrono::seconds(2) && g_site) {
					lastWatch = now;
					const auto rel = *reinterpret_cast<const std::int32_t*>(g_site + 1);
					if (rel != g_siteRel) { g_siteRel = rel; logger::info("hook: another mod has wrapped the input call after ours - it may see the pad before this plugin"); }
				}
			}
			static auto lastFront = now;
			if (now - lastFront > std::chrono::milliseconds(500)) { lastFront = now; EnsureFront(); }
			for (auto it = g_pulses.begin(); it != g_pulses.end();) {
				if (it->due <= now) { Send(it->name, it->code, false, 0.07F); it = g_pulses.erase(it); } else ++it;
			}
			for (auto it = g_pendingTap.begin(); it != g_pendingTap.end();) {
				if (it->second.due <= now) { PulseAction(it->second.action, it->second.phys); g_lastTap.erase(it->first); it = g_pendingTap.erase(it); } else ++it;
			}
			for (auto& [id, p] : g_press) {
				if (p.plain || p.holdFired || p.promoted || p.passed) continue;
				if (std::chrono::duration_cast<std::chrono::milliseconds>(now - p.t0).count() < S().holdMs) continue;
				if (p.isMod) {
					if (Ready()) Promote(p); else p.holdFired = true;
				} else if (!p.hold.empty()) {
					p.holdFired = true;
					if (Ready()) StartHeld(p, p.hold);
				}
			}
			std::erase_if(g_panic, [&](const auto& k) { return now - k.second.seen > kPanicStale; });
			if (!S().safetySwitch) {
				g_off = false;  // switched off in the menu: never leave the mod stuck off
			} else if (g_panic.size() < 2) {
				g_panicFired = false;
			} else if (!g_panicFired) {
				bool all = true;
				for (auto& [id, k] : g_panic) if (std::chrono::duration<float>(now - k.since).count() < 3.0F) all = false;
				if (all) {
					g_off = !g_off;
					g_panicFired = true;
					g_press.clear(); g_modHeld = false; g_pendingTap.clear();
					logger::info("PANIC (Start + Back, 3 s): Goat's Gamepad is now {}", g_off ? "OFF" : "ON");
					RE::SendHUDMessage::ShowHUDMessage(g_off ? "Goat's Gamepad: OFF" : "Goat's Gamepad: ON");
				}
			}
		}
	}

	bool Off() { return g_off; }

	void Install()
	{
		auto* idm = RE::BSInputDeviceManager::GetSingleton();
		if (!idm) { logger::error("core: no input manager"); return; }
		idm->AddEventSink(&g_sink);
		auto& source = *static_cast<RE::BSTEventSource<RE::InputEvent*>*>(idm);
		auto& sinks = source.sinks;
		RE::BSSpinLockGuard guard(source.lock);
		auto it = std::find(sinks.begin(), sinks.end(), &g_sink);
		if (it != sinks.end()) std::rotate(sinks.begin(), it, it + 1);
		logger::info("core: input sink installed first of {} listeners", sinks.size());
		std::thread([]() {
			int ticks = 0;
			for (;;) {
				std::this_thread::sleep_for(std::chrono::milliseconds(30));
				if (auto* t = SKSE::GetTaskInterface()) {
					t->AddTask([]() { Tick(); });
					if (++ticks == 200) t->AddTask([]() { InstallHook(); });  // ~6 s after the game finished loading its data: every other mod has placed its own hook by now
				}
			}
		}).detach();
	}

	void OnLoad()
	{
		g_press.clear(); g_modHeld = false; g_lastTap.clear(); g_pendingTap.clear(); g_pulses.clear();
	}
}
