// steam_health_smoke: reading Steam's workshop_log.txt (src/steam_health.h).
//   steam_health_smoke           the rules, on text made here
//   steam_health_smoke --live    also prints this PC's verdict (read-only)
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/steam_health.h"

static int g_count = 0, g_failures = 0;

static void Check(const char* name, bool ok)
{
	++g_count;
	if (!ok)
	{
		++g_failures;
		std::printf("FAIL %s\n", name);
	}
}

static const char kStart[] = "[2026-12-04 07:33:17] Client version: 1796257707\n";
static const char kSkip1[] = "[2026-12-04 07:32:01] [AppID 4000] No workshop depot defined, skipping non-legacy item 3847595498\n";
static const char kSkip2[] = "[2026-12-04 07:40:02] [AppID 4000] No workshop depot defined, skipping non-legacy item 3848152011\n";
static const char kOther[] = "[2026-12-04 07:40:58] [AppID 4000] GetDetails request 0x79 - batch (0-1 of 1) => not in cache, requesting from Steam\n";
static const char kOtherApp[] = "[2026-12-04 07:41:00] [AppID 440] No workshop depot defined, skipping non-legacy item 1\n";

int main(int argc, char** argv)
{
	using steam_health::ParseWorkshopLog;

	{
		auto r = ParseWorkshopLog("");
		Check("empty: found, not broken", r.found && !r.broken && r.skipped == 0 && r.last.empty());
	}
	{
		auto r = ParseWorkshopLog(std::string(kStart) + kOther);
		Check("started, nothing skipped: fine", !r.broken && r.skipped == 0);
	}
	{
		auto r = ParseWorkshopLog(std::string(kStart) + kSkip1 + kOther + kSkip2);
		Check("skips after the start: broken", r.broken && r.skipped == 2);
		Check("the last skip's time", r.last == "2026-12-04 07:40:02");
	}
	{
		auto r = ParseWorkshopLog(std::string(kSkip1) + kSkip2 + kStart + kOther);
		Check("skips before a restart: fine now", !r.broken && r.skipped == 0 && r.last.empty());
	}
	{
		auto r = ParseWorkshopLog(std::string(kSkip1) + kOther);
		Check("no start in the tail: the skips count", r.broken && r.skipped == 1);
	}
	{
		auto r = ParseWorkshopLog(std::string(kStart) + kOtherApp);
		Check("another game's skips: not ours", !r.broken);
	}
	{
		std::string crlf = std::string(kStart) + kSkip1;
		crlf.insert(crlf.find('\n'), "\r");
		std::string noEnd(kSkip2);
		noEnd.pop_back();
		auto r = ParseWorkshopLog(crlf + noEnd);
		Check("CRLF and no last newline", r.broken && r.skipped == 2 && r.last == "2026-12-04 07:40:02");
	}
	{
		auto r = ParseWorkshopLog("[AppID 4000] No workshop depot defined, skipping non-legacy item 5\n");
		Check("a skip without a time: broken, no time", r.broken && r.last.empty());
	}

	if (argc > 1 && std::strcmp(argv[1], "--live") == 0)
	{
		auto r = steam_health::ReadWorkshopLog();
		std::printf("live: found=%d broken=%d skipped=%d last=%s\n", r.found, r.broken, r.skipped, r.last.c_str());
	}

	std::printf("%d checks, %d failed\n", g_count, g_failures);
	return g_failures ? 1 : 0;
}
