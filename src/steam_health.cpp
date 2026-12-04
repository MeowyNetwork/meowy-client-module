#include "steam_health.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <share.h>

#include <cstdio>
#include <cstring>

namespace
{
	constexpr long kTail = 512 * 1024;
	const char kStart[] = "] Client version:";
	const char kSkip[] = "[AppID 4000] No workshop depot defined";

	bool Has(const char* begin, const char* end, const char* what)
	{
		const size_t n = std::strlen(what);
		for (const char* p = begin; p + n <= end; ++p)
			if (std::memcmp(p, what, n) == 0)
				return true;
		return false;
	}

	std::wstring SteamFolder()
	{
		wchar_t buf[MAX_PATH] = {};
		DWORD size = sizeof(buf);
		if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
			return L"";
		std::wstring out(buf);
		for (wchar_t& c : out)
			if (c == L'/')
				c = L'\\';
		while (!out.empty() && out.back() == L'\\')
			out.pop_back();
		return out;
	}
}

namespace steam_health
{
	WorkshopLog ParseWorkshopLog(const std::string& text)
	{
		WorkshopLog r;
		r.found = true;
		const char* p = text.data();
		const char* const end = p + text.size();
		while (p < end)
		{
			const char* eol = static_cast<const char*>(std::memchr(p, '\n', end - p));
			const char* lineEnd = eol ? eol : end;
			if (Has(p, lineEnd, kStart))
			{
				r.broken = false;
				r.skipped = 0;
				r.last.clear();
			}
			else if (Has(p, lineEnd, kSkip))
			{
				r.broken = true;
				++r.skipped;
				// "[yyyy-mm-dd hh:mm:ss]"
				if (lineEnd - p >= 21 && p[0] == '[' && p[20] == ']')
					r.last.assign(p + 1, 19);
			}
			p = eol ? eol + 1 : end;
		}
		return r;
	}

	WorkshopLog ReadWorkshopLog()
	{
		const std::wstring steam = SteamFolder();
		if (steam.empty())
			return WorkshopLog();
		// Shared: Steam has it open for writing (_wfopen_s would be refused).
		FILE* f = _wfsopen((steam + L"\\logs\\workshop_log.txt").c_str(), L"rb", _SH_DENYNO);
		if (!f)
			return WorkshopLog();
		long from = 0;
		if (fseek(f, 0, SEEK_END) == 0)
		{
			const long size = ftell(f);
			from = size > kTail ? size - kTail : 0;
		}
		std::string text;
		if (fseek(f, from, SEEK_SET) == 0)
		{
			text.resize(kTail);
			text.resize(fread(text.data(), 1, text.size(), f));
		}
		fclose(f);
		if (from > 0)
		{
			// Starts mid-line: from the next whole one.
			const size_t nl = text.find('\n');
			text.erase(0, nl == std::string::npos ? text.size() : nl + 1);
		}
		return ParseWorkshopLog(text);
	}
}
