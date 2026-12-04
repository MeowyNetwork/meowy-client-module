#include "server_index.h"
#include "brand.h"
#include "net_http.h"
#include "thread_util.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <mutex>

namespace
{
	constexpr size_t kMaxBody = 4 * 1024 * 1024;   // unpacked; ~0.7 MB in 2026
	constexpr size_t kMaxPings = 256 * 1024;

	std::mutex g_mutex;
	server_index::Result g_result;   // waiting for Take
	std::string g_etag;              // of the last whole "ok" body, for If-None-Match
	std::string g_last = "never";    // for Describe
	std::atomic<bool> g_fetching{ false };

	// Where the index is (tests point it at a local stub). Read on the worker,
	// set before any fetch.
	std::wstring g_host = MEOWY_BRAND_HOST_W;
	INTERNET_PORT g_port = INTERNET_DEFAULT_HTTPS_PORT;
	bool g_secure = true;
	const wchar_t* const kPath = L"/api/pack/index";

	server_index::Result Get(const std::string& etag, std::string& etagOut)
	{
		server_index::Result r;
		r.ready = true;
		net_http::Request req;
		req.host = g_host;
		req.port = g_port;
		req.secure = g_secure;
		req.path = kPath;
		req.headers = L"Accept: application/json\r\n";
		req.etag = etag;
		req.maxBody = kMaxBody;
		req.readHeader = L"X-Meowy-Geo";
		// The index must be quick or it's no use: Steam's own list is the fallback.
		req.t.resolve = 3000;
		req.t.connect = 3000;
		req.t.send = 4000;
		req.t.receive = 6000;
		req.t.totalMs = 20000;
		net_http::Response resp = net_http::Session::Shared().Send(req);
		if (resp.status == 0)
			r.status = "error: " + resp.error;
		else
		{
			r.geo = resp.header;
			if (r.geo.size() > 32)
				r.geo.clear();
			if (resp.status == 304 && !etag.empty())
			{
				r.status = "same";
				etagOut = etag;
			}
			else if (resp.status != 200)
				r.status = "error: HTTP " + std::to_string(resp.status);
			else if (!resp.complete)
				// Only a body that arrived whole is "ok", and only then is its ETag
				// kept: a cut-off one would make the next fetch's If-None-Match say
				// "same" to a body Lua couldn't read.
				r.status = resp.error == "too big" ? "error: over 4 MB" : "error: " + resp.error;
			else if (resp.body.empty() || resp.body[0] != '{')
				r.status = "error: not JSON";
			else
			{
				r.status = "ok";
				r.body = std::move(resp.body);
				etagOut = resp.etag;
				if (etagOut.size() > 64)
					etagOut.clear();
			}
		}
		return r;
	}

	// The history (server_index.h): its own result, ETag and flag, so it never
	// waits on, or is mistaken for, an index fetch.
	constexpr size_t kMaxHistory = 2 * 1024 * 1024;
	const wchar_t* const kHistoryPath = L"/api/pack/history";
	const char kHistoryHead[] = "meowy-history 1 ";
	server_index::Result g_history;
	std::string g_historyEtag;
	std::atomic<bool> g_historyFetching{ false };

	server_index::Result GetHistory(const std::string& etag, std::string& etagOut)
	{
		server_index::Result r;
		r.ready = true;
		net_http::Request req;
		req.host = g_host;
		req.port = g_port;
		req.secure = g_secure;
		req.path = kHistoryPath;
		req.headers = L"Accept: text/plain\r\n";
		req.etag = etag;
		req.maxBody = kMaxHistory;
		req.t.resolve = 3000;
		req.t.connect = 3000;
		req.t.send = 4000;
		req.t.receive = 6000;
		req.t.totalMs = 20000;
		net_http::Response resp = net_http::Session::Shared().Send(req);
		if (resp.status == 0)
			r.status = "error: " + resp.error;
		else if (resp.status == 304 && !etag.empty())
		{
			r.status = "same";
			etagOut = etag;
		}
		else if (resp.status != 200)
			r.status = "error: HTTP " + std::to_string(resp.status);
		else if (!resp.complete)
			r.status = "error: " + resp.error;
		else if (resp.body.compare(0, sizeof(kHistoryHead) - 1, kHistoryHead) != 0)
			r.status = "error: not a history";
		else
		{
			r.status = "ok";
			r.body = std::move(resp.body);
			etagOut = resp.etag;
			if (etagOut.size() > 64)
				etagOut.clear();
		}
		return r;
	}

	// The map search (server_index.h): its own result and flag.
	constexpr size_t kMaxMap = 64 * 1024;
	server_index::Result g_map;
	std::atomic<bool> g_mapFetching{ false };

	// The shared Workshop list (server_index.h): its own result and flag.
	server_index::Result g_shared;
	std::atomic<bool> g_sharedFetching{ false };

	// A small JSON GET (the map search, a shared list). `query` is URL-safe:
	// the callers let only [A-Za-z0-9_.:-] through.
	server_index::Result GetSmall(const wchar_t* path, const std::string& query)
	{
		server_index::Result r;
		r.ready = true;
		net_http::Request req;
		req.host = g_host;
		req.port = g_port;
		req.secure = g_secure;
		req.path = path + std::wstring(query.begin(), query.end());
		req.headers = L"Accept: application/json\r\n";
		req.maxBody = kMaxMap;
		req.t.resolve = 3000;
		req.t.connect = 3000;
		req.t.send = 3000;
		req.t.receive = 8000;
		req.t.totalMs = 10000;
		net_http::Response resp = net_http::Session::Shared().Send(req);
		if (resp.status == 0)
			r.status = "error: " + resp.error;
		else if (resp.status != 200)
			r.status = "error: HTTP " + std::to_string(resp.status);
		else if (!resp.complete)
			r.status = "error: " + resp.error;
		else if (resp.body.empty() || resp.body[0] != '{')
			r.status = "error: not JSON";
		else
		{
			r.status = "ok";
			r.body = std::move(resp.body);
		}
		return r;
	}

	std::wstring PingsPath(const std::wstring& dataDir)
	{
		return dataDir.empty() ? L"" : dataDir + L"\\pings.json";
	}
}

namespace server_index
{
	bool Fetch()
	{
		bool expected = false;
		if (!g_fetching.compare_exchange_strong(expected, true))
			return false;
		std::string etag;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			etag = g_etag;
		}
		const bool started = thread_util::Spawn(L"Meowy index", [etag] {
			// The flag is given back however the body ends (an exception too).
			thread_util::OnExit done([] { g_fetching = false; });
			const ULONGLONG start = GetTickCount64();
			std::string etagOut;
			Result r = Get(etag, etagOut);
			r.seconds = (GetTickCount64() - start) / 1000.0;
			std::lock_guard<std::mutex> lock(g_mutex);
			if (r.status == "ok" || r.status == "same")
				g_etag = etagOut;
			char line[160];
			snprintf(line, sizeof(line), "%s in %.2f s, %zu bytes%s", r.status.c_str(), r.seconds, r.body.size(), r.geo.empty() ? "" : ", located");
			g_last = line;
			g_result = std::move(r);
		}, thread_util::Priority::BelowNormal);
		if (!started)
		{
			g_fetching = false;
			std::lock_guard<std::mutex> lock(g_mutex);
			g_last = "couldn't start a thread for it";
		}
		return started;
	}

	Result Take()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		Result out;
		if (!g_result.ready)
			return out;
		out = std::move(g_result);
		g_result = Result();
		return out;
	}

	bool FetchHistory()
	{
		bool expected = false;
		if (!g_historyFetching.compare_exchange_strong(expected, true))
			return false;
		std::string etag;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			etag = g_historyEtag;
		}
		const bool started = thread_util::Spawn(L"Meowy index history", [etag] {
			thread_util::OnExit done([] { g_historyFetching = false; });
			const ULONGLONG start = GetTickCount64();
			std::string etagOut;
			Result r = GetHistory(etag, etagOut);
			r.seconds = (GetTickCount64() - start) / 1000.0;
			std::lock_guard<std::mutex> lock(g_mutex);
			if (r.status == "ok" || r.status == "same")
				g_historyEtag = etagOut;
			g_history = std::move(r);
		}, thread_util::Priority::BelowNormal);
		if (!started)
			g_historyFetching = false;
		return started;
	}

	Result TakeHistory()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		Result out;
		if (!g_history.ready)
			return out;
		out = std::move(g_history);
		g_history = Result();
		return out;
	}

	bool ValidMapName(const std::string& name)
	{
		if (name.empty() || name.size() > 64)
			return false;
		for (char c : name)
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-'))
				return false;
		return true;
	}

	bool FetchMap(const std::string& name)
	{
		if (!ValidMapName(name))
			return false;
		bool expected = false;
		if (!g_mapFetching.compare_exchange_strong(expected, true))
			return false;
		const bool started = thread_util::Spawn(L"Meowy map search", [name] {
			thread_util::OnExit done([] { g_mapFetching = false; });
			const ULONGLONG start = GetTickCount64();
			Result r = GetSmall(L"/api/pack/map?name=", name);
			r.seconds = (GetTickCount64() - start) / 1000.0;
			std::lock_guard<std::mutex> lock(g_mutex);
			g_map = std::move(r);
		}, thread_util::Priority::BelowNormal);
		if (!started)
			g_mapFetching = false;
		return started;
	}

	Result TakeMap()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		Result out;
		if (!g_map.ready)
			return out;
		out = std::move(g_map);
		g_map = Result();
		return out;
	}

	bool FetchShared(const std::string& address)
	{
		if (address.empty() || address.size() > 21 || address.find_first_not_of("0123456789.:") != std::string::npos)
			return false;
		bool expected = false;
		if (!g_sharedFetching.compare_exchange_strong(expected, true))
			return false;
		const bool started = thread_util::Spawn(L"Meowy shared list", [address] {
			thread_util::OnExit done([] { g_sharedFetching = false; });
			const ULONGLONG start = GetTickCount64();
			Result r = GetSmall(L"/api/pack/content?address=", address);
			r.seconds = (GetTickCount64() - start) / 1000.0;
			std::lock_guard<std::mutex> lock(g_mutex);
			g_shared = std::move(r);
		}, thread_util::Priority::BelowNormal);
		if (!started)
			g_sharedFetching = false;
		return started;
	}

	Result TakeShared()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		Result out;
		if (!g_shared.ready)
			return out;
		out = std::move(g_shared);
		g_shared = Result();
		return out;
	}

	std::string Describe()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		return std::string("server index: last fetch ") + g_last + (g_fetching ? " (fetching)" : "");
	}

	std::string LoadPings(const std::wstring& dataDir)
	{
		const std::wstring path = PingsPath(dataDir);
		if (path.empty())
			return "";
		FILE* f = _wfopen(path.c_str(), L"rb");
		if (!f)
			return "";
		std::string out(kMaxPings + 1, '\0');
		size_t n = fread(out.data(), 1, out.size(), f);
		fclose(f);
		if (n == 0 || n > kMaxPings || out[0] != '{')
			return "";
		out.resize(n);
		return out;
	}

	bool SavePings(const std::wstring& dataDir, const std::string& json)
	{
		const std::wstring path = PingsPath(dataDir);
		if (path.empty() || json.empty() || json.size() > kMaxPings || json[0] != '{')
			return false;
		// Written whole to a temporary file, then moved over the old one.
		const std::wstring tmp = path + L".tmp";
		FILE* f = _wfopen(tmp.c_str(), L"wb");
		if (!f)
			return false;
		const bool ok = fwrite(json.data(), 1, json.size(), f) == json.size();
		fclose(f);
		if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
		{
			DeleteFileW(tmp.c_str());
			return false;
		}
		return true;
	}

	namespace detail
	{
		void SetEndpoint(const std::wstring& host, unsigned short port, bool secure)
		{
			g_host = host;
			g_port = port;
			g_secure = secure;
		}
	}
}
