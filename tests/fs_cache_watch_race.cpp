// fs_cache_watch_race: how soon the download folder's change watch (src/fs_cache.h)
// sees a file another thread made without the hooks.
//   fs_cache_watch_race <scratch folder> [rounds]
// The worst case there is: one thread makes a file and says so through memory
// the moment its call returns; another, spinning on that, asks the cache at
// once. Windows tells the watch through the thread that armed it, so two
// shapes are tried: the asking thread armed the watch, and a thread that has
// since gone to sleep armed it. Prints how many asks said "not there" for a
// file that was, and how long after the first ask the right answer came.
#include "../src/fs_cache.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

using fs_cache::detail::Answer;

static Answer Ask(const std::string& path)
{
	return fs_cache::detail::LookupPath(path.c_str());
}

static void Put(const std::string& path)
{
	HANDLE h = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h != INVALID_HANDLE_VALUE)
		CloseHandle(h);
}

static double Micros(LARGE_INTEGER a, LARGE_INTEGER b)
{
	LARGE_INTEGER f;
	QueryPerformanceFrequency(&f);
	return static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / static_cast<double>(f.QuadPart);
}

static void Round(const char* what, const std::string& dir, int rounds)
{
	std::atomic<int> made{ -1 };
	std::atomic<int> want{ -1 };
	std::atomic<bool> stop{ false };
	std::thread writer([&] {
		int done = -1;
		while (!stop.load(std::memory_order_acquire))
		{
			const int next = want.load(std::memory_order_acquire);
			if (next == done)
			{
				YieldProcessor();
				continue;
			}
			Put(dir + "\\race" + std::to_string(next) + ".mdl");
			made.store(next, std::memory_order_release);
			done = next;
		}
	});
	int late = 0, never = 0;
	double worst = 0;
	for (int i = 0; i < rounds; ++i)
	{
		const std::string path = dir + "\\race" + std::to_string(i) + ".mdl";
		if (Ask(path) != Answer::Absent)   // known absent before it is made
			++never;
		want.store(i, std::memory_order_release);
		while (made.load(std::memory_order_acquire) != i)
			YieldProcessor();
		LARGE_INTEGER a, b;
		QueryPerformanceCounter(&a);
		if (Ask(path) != Answer::Present)
		{
			++late;
			int tries = 0;
			while (Ask(path) != Answer::Present && ++tries < 2000000)
				YieldProcessor();
			QueryPerformanceCounter(&b);
			const double us = Micros(a, b);
			if (us > worst)
				worst = us;
		}
		DeleteFileA(path.c_str());   // the folder stays small, so every round costs the same
	}
	stop = true;
	writer.join();
	std::printf("%s: %d rounds, %d first asks said \"not there\" for a file that was (right answer within %.0f microseconds at worst), %d odd\n",
		what, rounds, late, worst, never);
}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::printf("usage: fs_cache_watch_race <scratch folder> [rounds]\n");
		return 2;
	}
	const int rounds = argc > 2 ? std::atoi(argv[2]) : 2000;
	char full[MAX_PATH];
	GetFullPathNameA(argv[1], MAX_PATH, full, nullptr);
	const std::string dl = std::string(full) + "\\garrysmod\\download";
	CreateDirectoryA((std::string(full) + "\\garrysmod").c_str(), nullptr);
	CreateDirectoryA(dl.c_str(), nullptr);
	CreateDirectoryA((dl + "\\models").c_str(), nullptr);
	fs_cache::detail::SetPlayAnswersForTest(true);

	// The asking thread arms the watch itself (its first ask does).
	fs_cache::detail::Clear();
	Round("asker armed the watch", dl + "\\models", rounds);

	// A thread that then sleeps arms it; this one only asks.
	fs_cache::detail::Clear();
	std::atomic<bool> armed{ false }, done{ false };
	std::thread sleeper([&] {
		Ask(dl + "\\models\\arm.mdl");
		armed = true;
		while (!done.load())
			Sleep(50);
	});
	while (!armed.load())
		Sleep(1);
	Round("a sleeping thread armed the watch", dl + "\\models", rounds);
	done = true;
	sleeper.join();
	fs_cache::detail::SetPlayAnswersForTest(false);
	fs_cache::detail::Clear();
	return 0;
}
