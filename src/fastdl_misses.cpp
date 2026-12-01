#include "fastdl_misses.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "file_probes.h"
#include "file_util.h"
#include "connect_watch.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <sstream>

namespace fastdl_misses
{
	namespace detail
	{
		std::string DownloadingPath(const std::string& status)
		{
			static const std::string kTail = " is downloading";
			if (status.size() <= kTail.size() || status.compare(status.size() - kTail.size(), kTail.size(), kTail) != 0)
				return std::string();
			// "<n>/<m>" first.
			size_t i = 0;
			while (i < status.size() && status[i] >= '0' && status[i] <= '9')
				++i;
			if (i == 0 || i >= status.size() || status[i] != '/')
				return std::string();
			const size_t dash = status.find(" - ", i);
			if (dash == std::string::npos)
				return std::string();
			std::string path = status.substr(dash + 3, status.size() - kTail.size() - (dash + 3));
			if (path.empty() || path.size() > 260)
				return std::string();
			for (char& c : path)
			{
				if (c == '\\')
					c = '/';
				else if (c >= 'A' && c <= 'Z')
					c = static_cast<char>(c - 'A' + 'a');
			}
			static const std::string kBz2 = ".bz2";
			if (path.size() > kBz2.size() && path.compare(path.size() - kBz2.size(), kBz2.size(), kBz2) == 0)
				path.resize(path.size() - kBz2.size());
			// Only a relative path inside the game's folders.
			if (path[0] == '/' || path.find("..") != std::string::npos || path.find(':') != std::string::npos)
				return std::string();
			return path;
		}

		Record Parse(const std::string& text)
		{
			Record r;
			std::istringstream in(text);
			std::string line;
			while (std::getline(in, line) && r.size() < kMaxEntries)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				std::istringstream ls(line);
				Entry e;
				std::string path;
				if (!(ls >> e.misses >> e.skips))
					continue;
				std::getline(ls >> std::ws, path);
				if (path.empty() || e.misses < 0 || e.skips < 0)
					continue;
				e.misses = std::min(e.misses, 100);
				r[path] = e;
			}
			return r;
		}

		std::string Format(const Record& r)
		{
			std::string out;
			for (const auto& kv : r)
				out += std::to_string(kv.second.misses) + " " + std::to_string(kv.second.skips) + " " + kv.first + "\n";
			return out;
		}

		std::vector<std::string> ToSkip(const Record& r)
		{
			std::vector<std::string> out;
			for (const auto& kv : r)
				if (kv.second.misses >= kMissesToSkip && kv.second.skips < kSkipsBeforeRetry)
					out.push_back(kv.first);
			return out;
		}

		void Update(Record& r, const std::set<std::string>& tried, const std::set<std::string>& skipped,
			bool (*present)(const std::string& path, void* ctx), void* ctx)
		{
			for (const std::string& p : tried)
			{
				if (present(p, ctx))
				{
					r.erase(p);   // it came (or was there all along): nothing to remember
					continue;
				}
				if (r.size() >= kMaxEntries && r.find(p) == r.end())
					continue;
				Entry& e = r[p];
				e.misses = std::min(e.misses + 1, 100);
				e.skips = 0;
			}
			for (const std::string& p : skipped)
			{
				auto it = r.find(p);
				if (it == r.end() || tried.count(p))
					continue;
				// Answered for this join: after enough of them, ask once more
				// (one miss short of being skipped again).
				if (++it->second.skips >= kSkipsBeforeRetry)
				{
					it->second.misses = kMissesToSkip - 1;
					it->second.skips = 0;
				}
			}
		}
	}

#ifdef _WIN32
	namespace
	{
		bool g_enabled = true;
		bool g_joining = false;
		bool g_downloadsDone = false;
		std::wstring g_dataDir;
		std::string g_address;
		std::set<std::string> g_tried, g_skipped;
		std::string g_last = "no join yet";

		std::wstring Widen(const std::string& s)
		{
			std::wstring w;
			w.reserve(s.size());
			for (char c : s)
				w += static_cast<wchar_t>(static_cast<unsigned char>(c));
			return w;
		}

		std::wstring RecordPath()
		{
			std::string name;
			for (char c : g_address)
				name += (c == ':' || c == '/' || c == '\\') ? '_' : c;
			return g_dataDir + L"\\fastdl_misses\\" + Widen(name) + L".txt";
		}

		struct PresentCtx { std::wstring gameDir; };
		bool Present(const std::string& path, void* ctx)
		{
			const std::wstring& game = static_cast<PresentCtx*>(ctx)->gameDir;
			std::wstring rel = Widen(path);
			std::replace(rel.begin(), rel.end(), L'/', L'\\');
			for (const std::wstring& base : { game + L"\\download\\", game + L"\\" })
			{
				const DWORD a = GetFileAttributesW((base + rel).c_str());
				if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY))
					return true;
			}
			return false;
		}
	}

	void SetEnabled(bool on)
	{
		g_enabled = on;
		if (!on)
			file_probes::SetPresent({});
	}

	namespace
	{
		bool g_armed = false;

		// Reads the server's record and arms the answers, once per join, as soon
		// as the server's address is known.
		void Arm(const std::string& address)
		{
			if (g_armed || address.empty())
				return;
			g_armed = true;
			g_address = address;
			if (!g_enabled || g_dataDir.empty())
				return;
			const Record r = detail::Parse(file_util::ReadSmall(RecordPath(), 4 * 1024 * 1024));
			const std::vector<std::string> skip = detail::ToSkip(r);
			g_skipped.insert(skip.begin(), skip.end());
			std::vector<std::string> rel;
			for (std::string p : skip)
			{
				std::replace(p.begin(), p.end(), '/', '\\');
				rel.push_back(p);
			}
			file_probes::SetPresent(rel);
		}
	}

	namespace
	{
		std::mutex g_m;   // the engine's log line (OnConnect) and the menu's calls

		void Reset()
		{
			g_joining = true;
			g_armed = false;
			g_downloadsDone = false;
			g_address.clear();
			g_tried.clear();
			g_skipped.clear();
		}

		// "Connecting to <address>": the engine checks the server's download
		// list within the same long frame, before the menu's Lua runs again, so
		// the answers are armed from here.
		void OnConnect(const std::string& address)
		{
			try
			{
				std::lock_guard<std::mutex> lock(g_m);
				if (g_dataDir.empty())
					return;
				Reset();
				Arm(address);
			}
			catch (...)
			{
			}
		}
	}

	void Init(const std::wstring& dataDir)
	{
		{
			std::lock_guard<std::mutex> lock(g_m);
			g_dataDir = dataDir;
		}
		// The engine skips a listed file only when it exists and its size isn't 0
		// (CDownloadManager::Queue: FileExists, then Size, which opens it): an
		// open of a skipped file is given this one-byte file of the pack's own.
		const std::wstring standIn = dataDir + L"\\fastdl_standin.bin";
		if (GetFileAttributesW(standIn.c_str()) == INVALID_FILE_ATTRIBUTES)
			file_util::WriteAtomic(standIn, std::string(1, '\0'), file_util::Durability::Relaxed);
		file_probes::SetPresentStandIn(standIn);
		connect_watch::SetOnConnect(&OnConnect);
	}

	void JoinBegin(const std::wstring& dataDir, const std::string& address)
	{
		std::lock_guard<std::mutex> lock(g_m);
		g_dataDir = dataDir;
		// Already begun by the engine's "Connecting to" line: keep what's armed.
		if (g_joining && g_armed)
			return;
		Reset();
		Arm(address);
	}

	void Status(const std::string& status, const std::string& address)
	{
		std::lock_guard<std::mutex> lock(g_m);
		if (!g_joining)
			return;
		// The engine prints "Connecting to <address>" a moment after loading begins.
		Arm(address);
		const std::string p = detail::DownloadingPath(status);
		if (!p.empty())
			g_tried.insert(p);
		if (status.compare(0, 15, "Loading the map") == 0)
		{
			g_downloadsDone = true;
			file_probes::SetPresent({});
		}
	}

	void JoinEnd(const std::wstring& gameDir)
	{
		std::lock_guard<std::mutex> lock(g_m);
		if (!g_joining)
			return;
		g_joining = false;
		const unsigned answered = file_probes::PresentAnswered();
		const std::string seen = file_probes::PresentSeen();
		file_probes::SetPresent({});
		if (!g_enabled || g_address.empty() || !g_downloadsDone)
		{
			g_last = g_address.empty() ? "last join: no address" : ("last join to " + g_address + ": didn't get through its downloads");
			return;
		}
		Record r = detail::Parse(file_util::ReadSmall(RecordPath(), 4 * 1024 * 1024));
		PresentCtx ctx{ gameDir };
		detail::Update(r, g_tried, g_skipped, &Present, &ctx);
		CreateDirectoryW((g_dataDir + L"\\fastdl_misses").c_str(), nullptr);
		if (r.empty())
			DeleteFileW(RecordPath().c_str());
		else
			file_util::WriteAtomic(RecordPath(), detail::Format(r), file_util::Durability::Relaxed);
		size_t missing = 0;
		for (const std::string& p : g_tried)
			if (!Present(p, &ctx))
				++missing;
		g_last = "last join to " + g_address + ": " + std::to_string(g_skipped.size()) + " never-delivered file(s) skipped ("
			+ std::to_string(answered) + " checks answered), " + std::to_string(g_tried.size()) + " asked for, "
			+ std::to_string(missing) + " of them didn't arrive; " + std::to_string(r.size()) + " file(s) on record for this server"
			+ (g_skipped.empty() ? std::string() : "; seen by: " + seen);
	}

	std::string Describe()
	{
		std::lock_guard<std::mutex> lock(g_m);
		return std::string(g_enabled ? "on" : "off") + "; " + g_last;
	}
#else
	void Init(const std::wstring&) {}
	void SetEnabled(bool) {}
	void JoinBegin(const std::wstring&, const std::string&) {}
	void Status(const std::string&, const std::string&) {}
	void JoinEnd(const std::wstring&) {}
	std::string Describe() { return "unsupported"; }
#endif
}
