// fastdl_misses_smoke: files a server never delivers (src/fastdl_misses.h), the
// pure parts: reading the loading statuses, the record, and when a file is skipped.
#include <cstdio>
#include <set>
#include <string>

#include "../src/fastdl_misses.h"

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

static bool PresentIfInSet(const std::string& p, void* ctx)
{
	return static_cast<std::set<std::string>*>(ctx)->count(p) != 0;
}

int main()
{
	using namespace fastdl_misses;
	using detail::DownloadingPath;
	Check("status: plain", DownloadingPath("3/768 - materials/atlaschat/plus.png.bz2 is downloading") == "materials/atlaschat/plus.png");
	Check("status: with a size", DownloadingPath("3/768 (1.6 KB) - materials/atlaschat/plus.png.bz2 is downloading") == "materials/atlaschat/plus.png");
	Check("status: no .bz2", DownloadingPath("254/304 - materials/highs/shader3.vmt is downloading") == "materials/highs/shader3.vmt");
	Check("status: lowercase, forward slashes", DownloadingPath("1/2 - Materials\\Foo\\Bar.VMT is downloading") == "materials/foo/bar.vmt");
	Check("status: other statuses", DownloadingPath("Loading the map...").empty() && DownloadingPath("Workshop Complete!").empty()
		&& DownloadingPath("12/31 (1.3 GB total) - Downloaded!").empty() && DownloadingPath("Downloaded 5 of 1772 Lua files").empty());
	Check("status: no count", DownloadingPath("materials/x.vmt is downloading").empty());
	Check("status: nothing outside the game folder", DownloadingPath("1/2 - ../../evil.dll is downloading").empty()
		&& DownloadingPath("1/2 - C:/x.dll is downloading").empty() && DownloadingPath("1/2 - /etc/x is downloading").empty());

	// The record, round trip.
	Record r;
	r["materials/a.vmt"] = { 2, 0 };
	r["sound/b.wav"] = { 1, 0 };
	const Record back = detail::Parse(detail::Format(r));
	Check("record: round trip", back.size() == 2 && back.at("materials/a.vmt").misses == 2 && back.at("sound/b.wav").misses == 1);
	Check("record: junk lines skipped", detail::Parse("x y z\n\n2 0\n-1 0 a.vmt\n3 1 ok/c.vmt\r\n").size() == 1);
	Check("record: a path with spaces", detail::Parse("2 0 materials/a b.vmt\n").count("materials/a b.vmt") == 1);

	// A file asked for and never delivered: one miss, then two, then skipped.
	Record s;
	std::set<std::string> none;
	std::set<std::string> tried = { "materials/x.vmt", "materials/y.vmt" };
	std::set<std::string> onDisk = { "materials/y.vmt" };   // y arrived
	detail::Update(s, tried, none, &PresentIfInSet, &onDisk);
	Check("update: a file that arrived isn't kept", s.count("materials/y.vmt") == 0 && s.at("materials/x.vmt").misses == 1);
	Check("update: one miss isn't enough", detail::ToSkip(s).empty());
	detail::Update(s, { "materials/x.vmt" }, none, &PresentIfInSet, &onDisk);
	Check("update: two misses in a row: skipped", detail::ToSkip(s).size() == 1 && detail::ToSkip(s)[0] == "materials/x.vmt");

	// Skipped joins count, and after enough the file is asked for again.
	for (int i = 0; i < kSkipsBeforeRetry - 1; ++i)
		detail::Update(s, none, { "materials/x.vmt" }, &PresentIfInSet, &onDisk);
	Check("retry: still skipped before the limit", detail::ToSkip(s).size() == 1);
	detail::Update(s, none, { "materials/x.vmt" }, &PresentIfInSet, &onDisk);
	Check("retry: asked for once more at the limit", detail::ToSkip(s).empty() && s.at("materials/x.vmt").misses == kMissesToSkip - 1);
	detail::Update(s, { "materials/x.vmt" }, none, &PresentIfInSet, &onDisk);
	Check("retry: still missing: skipped again", detail::ToSkip(s).size() == 1);
	onDisk.insert("materials/x.vmt");
	detail::Update(s, { "materials/x.vmt" }, none, &PresentIfInSet, &onDisk);
	Check("retry: the server fixed it: forgotten", s.empty());

	std::printf("%d checks, %d failed\n", g_count, g_failures);
	return g_failures ? 1 : 0;
}
