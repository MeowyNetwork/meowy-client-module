// read_ahead: small sequential reads answered from a window read ahead.
// A simulated file; every answer is compared with the file itself.

#include "../src/read_ahead.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace read_ahead;

static int g_failed = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++g_failed;
}

namespace
{
	struct File
	{
		std::vector<char> bytes;
		unsigned reads = 0;   // real reads made
		explicit File(size_t n) : bytes(n)
		{
			for (size_t i = 0; i < n; ++i)
				bytes[i] = static_cast<char>((i * 131 + i / 977) & 0xff);
		}
		uint32_t Read(uint64_t offset, uint32_t length, char* out)
		{
			++reads;
			if (offset >= bytes.size())
				return 0;
			const size_t n = std::min<size_t>(length, bytes.size() - static_cast<size_t>(offset));
			std::memcpy(out, bytes.data() + offset, n);
			return static_cast<uint32_t>(n);
		}
	};

	// What a hook does: ask the window, then serve, fill and serve, or pass.
	uint32_t Ask(Window& w, File& f, uint64_t offset, uint32_t length, char* out)
	{
		switch (w.Consider(offset, length))
		{
		case Window::Plan::Serve:
			return w.Copy(offset, length, out);
		case Window::Plan::Fill:
			w.Filled(offset, f.Read(offset, kWindow, w.Buffer()));
			return w.Copy(offset, length, out);
		default:
			return f.Read(offset, length, out);
		}
	}

	bool Same(const File& f, uint64_t offset, const char* got, uint32_t n)
	{
		return offset + n <= f.bytes.size() && std::memcmp(f.bytes.data() + offset, got, n) == 0;
	}
}

int main()
{
	// The map check: a whole file read 1 KB at a time, front to back.
	{
		File f(5 * kWindow + 12345);
		Window w;
		std::vector<char> buf(1024);
		bool same = true;
		uint64_t at = 0, total = 0;
		for (;;)
		{
			const uint32_t n = Ask(w, f, at, 1024, buf.data());
			if (n == 0)
				break;
			same = same && Same(f, at, buf.data(), n);
			at += n;
			total += n;
		}
		Check(same && total == f.bytes.size(), "sequential: every byte as the file has it, to the end");
		Check(f.reads <= 9, ("sequential: about one real read per MB (" + std::to_string(f.reads) + " reads for 5.01 MB)").c_str());
		Check(w.served > 5000, "sequential: almost all served from the window");
	}
	// A read that ends past the end of the file, and one at the end.
	{
		File f(3000);
		Window w;
		std::vector<char> buf(4096);
		Ask(w, f, 0, 1024, buf.data());
		Ask(w, f, 1024, 1024, buf.data());   // the second in a row: the window is filled
		const uint32_t n = Ask(w, f, 2048, 2048, buf.data());
		Check(n == 952 && Same(f, 2048, buf.data(), n), "end of file: the rest, as Windows gives it");
		Check(Ask(w, f, 3000, 1024, buf.data()) == 0, "end of file: a read at the end gets nothing");
	}
	// Not ours: big reads, jumps.
	{
		File f(3 * kWindow);
		Window w;
		std::vector<char> big(64 * 1024), buf(1024);
		const unsigned before = f.reads;
		Check(w.Consider(0, 64 * 1024) == Window::Plan::Pass, "big reads go to Windows");
		Ask(w, f, 0, 64 * 1024, big.data());
		Check(f.reads == before + 1, "big read: one real read");
		Check(w.Consider(500000, 1024) == Window::Plan::Pass, "a lone small read somewhere else goes to Windows");
		Check(w.Consider(501024, 1024) == Window::Plan::Fill, "the second small read in a row fills the window");
		w.Filled(501024, kWindow);
		Check(w.Consider(501024 + 2048, 1024) == Window::Plan::Serve, "a small read inside the window is served (even after a skip)");
		Check(w.Consider(10, 1024) == Window::Plan::Pass, "a jump back before the window goes to Windows");
	}
	// Reads that straddle the window's end: refilled from there, still the file's bytes.
	{
		File f(3 * kWindow);
		Window w;
		std::vector<char> buf(4096);
		bool same = true;
		uint64_t at = 100;   // not aligned
		for (int i = 0; i < 1000; ++i)   // 3 MB of the 3 MB file
		{
			const uint32_t n = Ask(w, f, at, 3000, buf.data());
			same = same && n == 3000 && Same(f, at, buf.data(), n);
			at += n;
		}
		Check(same, "unaligned 3 KB reads across window edges: every byte right");
	}
	std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "all passed", g_failed);
	return g_failed ? 1 : 0;
}
