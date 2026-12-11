#include "Capture.h"
#include "SKSEMenuFramework.h"

#include <Windows.h>
#include <atomic>
#include <mutex>
#include <thread>

namespace GG::Capture
{
	namespace
	{
		std::string g_row;
		Kind        g_kind{ Kind::None };
		bool        g_armed{ false };
		bool        g_prevKey[256]{};
		WORD        g_prevPad{ 0 };
		bool        g_prevLT{ false }, g_prevRT{ false };

		struct XState
		{
			DWORD dwPacketNumber;
			WORD  wButtons;
			BYTE  bLeftTrigger, bRightTrigger;
			SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY;
		};
		using XGetState = DWORD(WINAPI*)(DWORD, XState*);

		XGetState GetXInput()
		{
			static XGetState fn = []() -> XGetState {
				for (const char* dll : { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" }) {
					if (const auto m = ::LoadLibraryA(dll)) {
						if (const auto p = ::GetProcAddress(m, "XInputGetState")) {
							return reinterpret_cast<XGetState>(p);
						}
					}
				}
				return nullptr;
			}();
			return fn;
		}

		bool GameHasFocus()
		{
			DWORD pid = 0;
			::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
			return pid == ::GetCurrentProcessId();
		}

		bool PadNow(XState& st)
		{
			if (const auto fn = GetXInput()) {
				for (DWORD i = 0; i < 4; ++i) {
					if (fn(i, &st) == 0) {
						return true;
					}
				}
			}
			return false;
		}

		// our pad ids in the order SKSE numbers gamepad key codes from 266
		constexpr int kPad[16] = { 0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x1000, 0x2000, 0x4000, 0x8000, 9, 10 };
	}

	namespace
	{
		std::mutex                 g_mtx;
		std::atomic<int>           g_gen{ 0 };       // bumped by Begin / Cancel: a polling thread of an older generation stops
		std::atomic<bool>          g_waiting{ false };
		bool                       g_done{ false };  // result ready for the page (under g_mtx)
		int                        g_result{ 0 };
		std::atomic<long long>     g_finishedAt{ 0 };

		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// one sample: true when a press was found (out = value); cancelled = true when Esc was pressed
		bool Sample(int& out, bool& cancelled)
		{
			cancelled = false;
			if (!GameHasFocus()) {
				return false;
			}
			XState st{};
			const bool havePad = PadNow(st);
			const bool lt = havePad && st.bLeftTrigger > 100;
			const bool rt = havePad && st.bRightTrigger > 100;
			const WORD btn = havePad ? st.wButtons : 0;

			if (!g_armed) {  // whatever is already held when the capture starts does not count
				g_armed = true;
				g_prevPad = btn;
				g_prevLT = lt;
				g_prevRT = rt;
				for (int vk = 8; vk < 255; ++vk) {
					g_prevKey[vk] = (::GetAsyncKeyState(vk) & 0x8000) != 0;
				}
				return false;
			}

			const WORD fresh = static_cast<WORD>(btn & ~g_prevPad);
			const bool freshLT = lt && !g_prevLT;
			const bool freshRT = rt && !g_prevRT;
			g_prevPad = btn;
			g_prevLT = lt;
			g_prevRT = rt;
			int pad = 0;
			if (fresh) {
				WORD bit = 1;
				while (!(fresh & bit)) {
					bit = static_cast<WORD>(bit << 1);
				}
				pad = bit;
			} else if (freshLT) {
				pad = 9;
			} else if (freshRT) {
				pad = 10;
			}
			if (pad && g_kind != Kind::KeyOnly) {
				if (g_kind == Kind::PadButton) {
					out = pad;
				} else {
					out = 266;
					for (int i = 0; i < 16; ++i) {
						if (kPad[i] == pad) {
							out = 266 + i;
						}
					}
				}
				return true;
			}

			for (int vk = 8; vk < 255; ++vk) {  // Esc cancels any capture; other keys only count for AnyKey
				if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2) {
					continue;
				}
				const bool down = (::GetAsyncKeyState(vk) & 0x8000) != 0;
				const bool isNew = down && !g_prevKey[vk];
				g_prevKey[vk] = down;
				if (!isNew) {
					continue;
				}
				if (vk == VK_ESCAPE) {
					cancelled = true;
					return false;
				}
				if (g_kind != Kind::AnyKey && g_kind != Kind::KeyOnly) {
					continue;
				}
				const UINT sc = ::MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC_EX);
				int        dik = static_cast<int>(sc & 0xFF);
				if ((sc & 0xFF00) == 0xE000) {
					dik |= 0x80;
				}
				if (dik <= 0) {
					continue;
				}
				out = dik;
				return true;
			}
			return false;
		}

		// the menu framework reads the pad itself (A clicks the focused Set button, D-pad / LB / RB move focus), so a capture
		// switches its gamepad navigation off for as long as it waits, then back on 0.4 s after the press
		std::atomic<int> g_navSaved{ -1 };
		void NavOff()
		{
			if (const auto io = ImGuiMCP::GetIO()) {
				if (g_navSaved.load() < 0) {
					g_navSaved = io->ConfigFlags;
				}
				io->ConfigFlags &= ~(ImGuiMCP::ImGuiConfigFlags_NavEnableGamepad | ImGuiMCP::ImGuiConfigFlags_NavEnableKeyboard);
			}
		}
		void NavBack()
		{
			const int saved = g_navSaved.exchange(-1);
			if (saved >= 0) {
				if (const auto io = ImGuiMCP::GetIO()) {
					io->ConfigFlags |= (saved & (ImGuiMCP::ImGuiConfigFlags_NavEnableGamepad | ImGuiMCP::ImGuiConfigFlags_NavEnableKeyboard));
				}
			}
		}

		void Worker(int gen)
		{
			const auto start = NowMs();
			while (g_gen.load() == gen && NowMs() - start < 60000) {
				int  v = 0;
				bool cancelled = false;
				if (Sample(v, cancelled)) {
					std::lock_guard l(g_mtx);
					if (g_gen.load() == gen) {
						g_result = v;
						g_done = true;
						g_waiting = false;
						g_finishedAt = NowMs();
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(450));
					NavBack();
					return;
				}
				if (cancelled) {
					if (g_gen.load() == gen) {
						Cancel();
					}
					return;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(8));
			}
			if (g_gen.load() == gen) {  // gave up after a minute
				Cancel();
			}
			NavBack();
		}
	}

	void Begin(const std::string& row, Kind kind)
	{
		std::lock_guard l(g_mtx);
		g_row = row;
		g_kind = kind;
		g_armed = false;
		g_done = false;
		g_waiting = true;
		NavOff();
		const int gen = ++g_gen;
		std::thread(Worker, gen).detach();
	}

	void Cancel()
	{
		std::lock_guard l(g_mtx);
		++g_gen;
		NavBack();
		g_waiting = false;
		g_finishedAt = NowMs();
		g_row.clear();
		g_kind = Kind::None;
		g_armed = false;
		g_done = false;
	}

	const std::string& Row() { return g_row; }
	Kind               CurrentKind() { return g_kind; }
	bool               Waiting() { return g_waiting.load(); }
	bool               JustFinished() { return !g_waiting.load() && NowMs() - g_finishedAt.load() < 400; }

	bool Poll(int& out)
	{
		std::lock_guard l(g_mtx);
		if (!g_done) {
			return false;
		}
		g_done = false;
		out = g_result;
		g_row.clear();  // the page remembers its own row (Menu.cpp g_waitingRow)
		g_kind = Kind::None;
		return true;
	}
}
