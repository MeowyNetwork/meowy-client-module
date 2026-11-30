#include "gma_check.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "thread_util.h"
#endif

#include <cstring>
#include <mutex>

namespace gma_check
{
	namespace
	{
		constexpr size_t kMaxString = 64 * 1024;          // a name or description longer than this isn't a gma's
		constexpr uint32_t kMaxFiles = 1000000;
		constexpr uint64_t kMaxFileSize = 1ull << 40;     // 1 TB: an entry larger than this is nonsense

		// Reading from the start of the file. Each read says: got it, need more
		// bytes than were given (ask again with more), or the file ends first.
		enum class Got { Yes, More, Ends };
		struct Reader
		{
			const uint8_t* data;
			size_t len;
			uint64_t fileSize;
			size_t pos = 0;
			Got Need(size_t n) const
			{
				if (pos + n <= len)
					return Got::Yes;
				return len >= fileSize ? Got::Ends : Got::More;
			}
			uint64_t Le(size_t n)
			{
				uint64_t v = 0;
				for (size_t i = 0; i < n; ++i)
					v |= static_cast<uint64_t>(data[pos + i]) << (8 * i);
				pos += n;
				return v;
			}
			// A NUL-terminated string, skipped. NotGma when absurdly long.
			Got String(bool& absurd)
			{
				absurd = false;
				const size_t limit = len - pos < kMaxString ? len - pos : kMaxString;
				const void* nul = std::memchr(data + pos, 0, limit);
				if (nul)
				{
					pos = static_cast<const uint8_t*>(nul) - data + 1;
					return Got::Yes;
				}
				if (limit >= kMaxString)
				{
					absurd = true;
					return Got::Yes;
				}
				return len >= fileSize ? Got::Ends : Got::More;
			}
		};
	}

	bool Parse(const uint8_t* data, size_t len, uint64_t fileSize, Result& out)
	{
		out = Result();
		out.size = fileSize;
		Reader r{ data, len, fileSize };
		auto ends = [&]() { out.verdict = Verdict::Short; return true; };
		auto notGma = [&]() { out.verdict = Verdict::NotGma; return true; };
		Got g = r.Need(4 + 1 + 8 + 8);
		if (g == Got::More)
			return false;
		if (len >= 4 && std::memcmp(data, "GMAD", 4) != 0)
			return notGma();
		if (g == Got::Ends)
			return ends();
		r.pos = 4;
		const unsigned version = static_cast<unsigned>(r.Le(1));
		r.Le(8);   // SteamID
		r.Le(8);   // timestamp
		bool absurd = false;
		if (version > 1)
		{
			for (;;)   // required content, up to an empty string
			{
				const size_t at = r.pos;
				g = r.String(absurd);
				if (g == Got::More) return false;
				if (g == Got::Ends) return ends();
				if (absurd) return notGma();
				if (r.pos == at + 1)
					break;
			}
		}
		for (int i = 0; i < 3; ++i)   // name, description, author
		{
			g = r.String(absurd);
			if (g == Got::More) return false;
			if (g == Got::Ends) return ends();
			if (absurd) return notGma();
		}
		g = r.Need(4);   // the addon's version
		if (g != Got::Yes) return g == Got::More ? false : ends();
		r.Le(4);
		uint64_t total = 0;
		uint32_t files = 0;
		for (;;)
		{
			g = r.Need(4);
			if (g != Got::Yes) return g == Got::More ? false : ends();
			if (r.Le(4) == 0)
				break;
			g = r.String(absurd);
			if (g == Got::More) return false;
			if (g == Got::Ends) return ends();
			if (absurd) return notGma();
			g = r.Need(8 + 4);
			if (g != Got::Yes) return g == Got::More ? false : ends();
			const uint64_t size = r.Le(8);
			r.Le(4);   // CRC
			if (size > kMaxFileSize || ++files > kMaxFiles)
				return notGma();
			total += size;
		}
		out.files = files;
		out.needed = r.pos + total;
		out.verdict = fileSize >= out.needed ? Verdict::Whole : Verdict::Short;
		return true;
	}

	const char* Describe(Verdict v)
	{
		switch (v)
		{
		case Verdict::Whole: return "whole";
		case Verdict::Short: return "cut short";
		case Verdict::NotGma: return "not a gma";
		default: return "unreadable";
		}
	}

#ifdef _WIN32
	Result Check(const std::wstring& path)
	{
		Result out;
		HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
			OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
		if (h == INVALID_HANDLE_VALUE)
			return out;
		LARGE_INTEGER size{};
		if (!GetFileSizeEx(h, &size))
		{
			CloseHandle(h);
			return out;
		}
		const uint64_t fileSize = static_cast<uint64_t>(size.QuadPart);
		std::vector<uint8_t> buf;
		size_t want = 64 * 1024;
		for (;;)
		{
			if (want > fileSize)
				want = static_cast<size_t>(fileSize);
			const size_t have = buf.size();
			buf.resize(want);
			DWORD got = 0;
			if (want > have && (!ReadFile(h, buf.data() + have, static_cast<DWORD>(want - have), &got, nullptr) || got != want - have))
			{
				CloseHandle(h);
				out = Result();
				return out;
			}
			if (Parse(buf.data(), buf.size(), fileSize, out))
				break;
			if (want >= fileSize || want >= kMaxIndex)
			{
				out = Result();
				out.size = fileSize;
				out.verdict = Verdict::NotGma;   // an index larger than any gma's
				break;
			}
			want *= 4;
			if (want > kMaxIndex)
				want = kMaxIndex;
		}
		CloseHandle(h);
		return out;
	}

	namespace
	{
		std::mutex g_mutex;
		bool g_running = false;
		std::vector<Outcome> g_out;
	}

	bool Start(std::vector<Item> items)
	{
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			if (g_running)
				return false;
			g_running = true;
			g_out.clear();
		}
		const bool started = thread_util::Spawn(L"Meowy gma check", [items = std::move(items)] {
			thread_util::OnExit done([] {
				std::lock_guard<std::mutex> lock(g_mutex);
				g_running = false;
			});
			for (const Item& it : items)
			{
				Outcome o;
				o.id = it.id;
				o.legacy = it.legacy;
				o.result = Check(it.path);
				if (it.legacy && (o.result.verdict == Verdict::Short || o.result.verdict == Verdict::NotGma))
					o.deleted = DeleteFileW(it.path.c_str()) != FALSE;
				std::lock_guard<std::mutex> lock(g_mutex);
				g_out.push_back(std::move(o));
			}
		}, thread_util::Priority::BelowNormal);
		if (!started)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_running = false;
		}
		return started;
	}

	std::vector<Outcome> Take(bool& done)
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		std::vector<Outcome> out;
		out.swap(g_out);
		done = !g_running;
		return out;
	}
#else
	Result Check(const std::wstring&) { return Result(); }
	bool Start(std::vector<Item>) { return false; }
	std::vector<Outcome> Take(bool& done) { done = true; return {}; }
#endif
}
