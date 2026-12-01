#pragma once

// dxvk_boot: the start-up half of the Vulkan renderer's crash guard (dxvk.h),
// shared by the pack's d3d9.dll shim (src/dxvk_shim) and the pack. Header only,
// no dependencies: the shim is loaded by the game before anything else of the
// pack, and links nothing of it.
//
// Why: nothing of the pack runs before the game makes its Direct3D device. The
// start-up stub and the pack load from menu.lua, after the engine is up. So a
// DXVK that crashes the game while the device is made (a driver fault) would
// never be seen by the pack's guard, and every start would crash. The pack's
// d3d9.dll is a small shim of its own instead: at the game's first Direct3D
// call it reads dxvk_boot.txt (in %LOCALAPPDATA%\MeowyClientPack), counts this
// start as one on DXVK that hasn't reached the menu yet, and loads DXVK
// (dxvk_d3d9.dll beside it). The pack resets the count when it reaches the
// main menu. With kStartsBeforeFallback starts in a row that never got there,
// the shim loads Windows' own d3d9.dll instead and says so in the file; the
// pack then takes its files out and tells the player.
//
// dxvk_boot.txt: "pending=<n>\nfellback=<0|1>\n".

#include <string>

namespace dxvk_boot
{
	constexpr int kStartsBeforeFallback = 2;

	struct State
	{
		int pending = 0;        // starts on DXVK since the menu was last reached
		bool fellBack = false;  // the shim used Windows' d3d9.dll because of them
	};

	inline State Decode(const std::string& text)
	{
		State s;
		size_t at = 0;
		while (at < text.size())
		{
			size_t end = text.find('\n', at);
			if (end == std::string::npos)
				end = text.size();
			std::string line = text.substr(at, end - at);
			at = end + 1;
			if (!line.empty() && line[line.size() - 1] == '\r')
				line.erase(line.size() - 1);
			const size_t eq = line.find('=');
			if (eq == std::string::npos || eq + 1 >= line.size() || line.size() - eq > 6)
				continue;
			int n = 0;
			bool digits = true;
			for (size_t i = eq + 1; i < line.size(); ++i)
			{
				if (line[i] < '0' || line[i] > '9')
				{
					digits = false;
					break;
				}
				n = n * 10 + (line[i] - '0');
			}
			if (!digits)
				continue;
			const std::string k = line.substr(0, eq);
			if (k == "pending")
				s.pending = n > 1000 ? 1000 : n;
			else if (k == "fellback")
				s.fellBack = n == 1;
		}
		return s;
	}

	inline std::string Encode(const State& s)
	{
		const int p = s.pending < 0 ? 0 : (s.pending > 1000 ? 1000 : s.pending);
		return "pending=" + std::to_string(p) + "\nfellback=" + (s.fellBack ? "1" : "0") + "\n";
	}

	// The shim, once a start, before it loads anything: true = load DXVK (this
	// start is counted), false = Windows' d3d9.dll (the starts before never
	// reached the menu). `s` becomes what to write back.
	inline bool Choose(State& s)
	{
		if (s.pending >= kStartsBeforeFallback)
		{
			s.fellBack = true;
			return false;
		}
		s.pending += 1;
		s.fellBack = false;
		return true;
	}

	// The game's in-game browser (Chromium, libcef.dll) runs helper processes of
	// gmod.exe from the same folder ("gmod.exe --type=renderer ...", --type=utility,
	// --type=gpu-process), so they load the shim too. Chromium gives every
	// helper a --type= switch and the game's own process never has one.
	inline bool IsHelperProcess(const std::wstring& commandLine)
	{
		const std::wstring flag = L"--type=";
		for (size_t at = commandLine.find(flag); at != std::wstring::npos; at = commandLine.find(flag, at + 1))
		{
			// A switch of its own: at the start, or after a space (not inside a path or another argument).
			if (at == 0 || commandLine[at - 1] == L' ' || commandLine[at - 1] == L'\t')
				return true;
		}
		return false;
	}

	enum class Load
	{
		Dxvk,
		Windows,
	};

	// The shim's choice in a process. The game's own: Choose (counted; *write
	// says to write `s` back). A browser helper: Windows' d3d9.dll, with
	// nothing read or written. It never counts (helpers start and restart at
	// any time, after the menu reset the count, and would turn the switch off
	// for a crash that never happened), and Chromium runs on the Direct3D it
	// was made for, without a Vulkan device of its own in every helper.
	inline Load ChooseFor(State& s, bool helper, bool* write)
	{
		if (helper)
		{
			if (write)
				*write = false;
			return Load::Windows;
		}
		if (write)
			*write = true;
		return Choose(s) ? Load::Dxvk : Load::Windows;
	}

	// The pack at the main menu: whether the shim fell back this start (the
	// files come out, the player is told). `s` becomes what to write back:
	// counted from zero again.
	inline bool ReachedMenu(State& s)
	{
		const bool fell = s.fellBack;
		s.pending = 0;
		s.fellBack = false;
		return fell;
	}
}
