#include "dxvk.h"

#include <algorithm>
#include <cstring>

namespace dxvk
{
	const std::string& ConfText()
	{
		static const std::string text =
			"# Written by the Meowy Client Pack (Meowy settings, Performance, Vulkan renderer).\n"
			"# Removed again when that is turned off; edit it and the pack leaves it alone.\n"
			"d3d9.maxFrameLatency = 1\n"
			"dxvk.hideIntegratedGraphics = True\n";
		return text;
	}

	bool LooksLikeDxvk(const void* bytes, size_t len)
	{
		if (!bytes || len == 0)
			return false;
		const char* b = static_cast<const char*>(bytes);
		const char* e = b + len;
		auto has = [&](const char* needle) {
			const size_t n = std::strlen(needle);
			return std::search(b, e, needle, needle + n) != e;
		};
		return has("DXVK_CONFIG_FILE") && has("dxvk.conf");
	}

	bool LooksLikeShim(const void* bytes, size_t len)
	{
		if (!bytes || len < 2 || static_cast<const char*>(bytes)[0] != 'M' || static_cast<const char*>(bytes)[1] != 'Z')
			return false;
		const char* b = static_cast<const char*>(bytes);
		const char* e = b + len;
		const size_t n = std::strlen(kShimMarker);
		return std::search(b, e, kShimMarker, kShimMarker + n) != e;
	}

	Guard DecodeGuard(const std::string& text)
	{
		Guard g;
		size_t at = 0;
		while (at <= text.size())
		{
			size_t end = text.find('\n', at);
			if (end == std::string::npos)
				end = text.size();
			std::string line = text.substr(at, end - at);
			at = end + 1;
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			const size_t eq = line.find('=');
			if (eq == std::string::npos)
				continue;
			const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
			long long n = 0;
			bool digits = !v.empty() && v.size() <= 18;
			for (char c : v)
			{
				if (c < '0' || c > '9')
				{
					digits = false;
					break;
				}
				n = n * 10 + (c - '0');
			}
			if (!digits)
				continue;
			if (k == "started")
				g.started = n;
			else if (k == "active")
				g.active = n == 1;
			else if (k == "crashes")
				g.crashes = static_cast<int>(std::min<long long>(n, 1000));
			else if (k == "off")
				g.off = n == 1;
		}
		return g;
	}

	std::string EncodeGuard(const Guard& g)
	{
		return "started=" + std::to_string(g.started < 0 ? 0 : g.started) + "\n"
			+ "active=" + (g.active ? "1" : "0") + "\n"
			+ "crashes=" + std::to_string(std::max(0, std::min(g.crashes, 1000))) + "\n"
			+ "off=" + (g.off ? "1" : "0") + "\n";
	}

	Guard GuardStart(const Guard& last, bool crashed, bool active, long long now, bool* tripped)
	{
		Guard g = last;
		bool trip = false;
		// Only a start that ran on DXVK counts, either way; one without it
		// changes nothing (it says nothing about DXVK).
		if (last.active)
			g.crashes = crashed ? std::min(last.crashes + 1, 1000) : 0;
		if (active && g.crashes >= kCrashesBeforeOff)
		{
			g.off = true;
			g.crashes = 0;
			trip = true;
		}
		g.started = now < 0 ? 0 : now;
		g.active = active;
		if (tripped)
			*tripped = trip;
		return g;
	}

	Guard PlayerChose(const Guard& g)
	{
		Guard out = g;
		out.off = false;
		out.crashes = 0;
		return out;
	}

	const char* Describe(Loaded l)
	{
		switch (l)
		{
		case Loaded::NotYet: return "Direct3D isn't loaded yet";
		case Loaded::Windows: return "Windows' Direct3D 9";
		case Loaded::Ours: return "DXVK 3.1.1 (the pack's)";
		case Loaded::OtherDxvk: return "DXVK (not the pack's copy)";
		case Loaded::Other: return "a d3d9.dll that isn't Windows' or DXVK (a wrapper such as ReShade)";
		}
		return "?";
	}
}

#ifdef _WIN32
#include "pack_versions.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>
#include <cwctype>
#include <vector>

#pragma comment(lib, "cabinet.lib")

namespace dxvk
{
	namespace
	{
		std::wstring Lower(std::wstring s)
		{
			for (wchar_t& c : s)
				c = static_cast<wchar_t>(std::towlower(c));
			return s;
		}

		bool Exists(const std::wstring& p)
		{
			return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
		}

		// The whole file (shared with the loader, which keeps a loaded DLL open), at most max bytes.
		std::string ReadAll(const std::wstring& path, size_t max)
		{
			HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
			if (h == INVALID_HANDLE_VALUE)
				return std::string();
			std::string out;
			LARGE_INTEGER size = {};
			if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && static_cast<unsigned long long>(size.QuadPart) <= max)
			{
				out.resize(static_cast<size_t>(size.QuadPart));
				DWORD n = 0;
				if (!ReadFile(h, &out[0], static_cast<DWORD>(out.size()), &n, nullptr) || n != out.size())
					out.clear();
			}
			CloseHandle(h);
			return out;
		}

		// Written beside `path` and renamed into place, never over a file that's there.
		bool WriteNew(const std::wstring& path, const std::string& bytes)
		{
			const std::wstring temp = path + L".meowy-tmp";
			HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (h == INVALID_HANDLE_VALUE)
				return false;
			DWORD wrote = 0;
			bool ok = bytes.empty() || (WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &wrote, nullptr) && wrote == bytes.size());
			ok = FlushFileBuffers(h) && ok;
			CloseHandle(h);
			if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH))
				return true;
			DeleteFileW(temp.c_str());
			return false;
		}

		std::string Win32Error(DWORD e)
		{
			return "Windows error " + std::to_string(e);
		}
	}

	std::string Sha256(const void* data, size_t len)
	{
		BCRYPT_ALG_HANDLE alg = nullptr;
		BCRYPT_HASH_HANDLE hash = nullptr;
		std::string out;
		unsigned char digest[32];
		if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0
			&& BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0
			&& BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(len), 0) == 0
			&& BCryptFinishHash(hash, digest, sizeof digest, 0) == 0)
		{
			static const char* hex = "0123456789abcdef";
			for (unsigned char b : digest)
			{
				out += hex[b >> 4];
				out += hex[b & 15];
			}
		}
		if (hash)
			BCryptDestroyHash(hash);
		if (alg)
			BCryptCloseAlgorithmProvider(alg, 0);
		return out;
	}

	std::string Unpack(const void* data, size_t len)
	{
		if (!data || len == 0)
			return std::string();
		DECOMPRESSOR_HANDLE d = nullptr;
		if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d))
			return std::string();
		std::string out;
		SIZE_T need = 0;
		Decompress(d, data, len, nullptr, 0, &need);   // buffer mode: the size is in the header
		if (need > 0 && need <= 64u * 1024 * 1024)
		{
			out.resize(need);
			SIZE_T got = 0;
			if (!Decompress(d, data, len, &out[0], need, &got) || got != need)
				out.clear();
		}
		CloseDecompressor(d);
		return out;
	}

	Owner DllOwner(const std::wstring& path)
	{
		if (!Exists(path))
			return Owner::None;
		const std::string bytes = ReadAll(path, 64u * 1024 * 1024);
		if (LooksLikeShim(bytes.data(), bytes.size()))
			return Owner::Ours;
		return Sha256(bytes.data(), bytes.size()) == kDllSha256 ? Owner::Ours : Owner::Other;
	}

	Owner DxvkOwner(const std::wstring& path)
	{
		if (!Exists(path))
			return Owner::None;
		return pack_versions::Sha256File(path) == kDllSha256 ? Owner::Ours : Owner::Other;
	}

	Owner ConfOwner(const std::wstring& path)
	{
		if (!Exists(path))
			return Owner::None;
		return ReadAll(path, 64 * 1024) == ConfText() ? Owner::Ours : Owner::Other;
	}

	bool Installed(const Paths& p)
	{
		if (p.dll.empty())
			return false;
		const std::string shim = ReadAll(p.dll, 64u * 1024 * 1024);
		return LooksLikeShim(shim.data(), shim.size()) && DxvkOwner(p.dxvk) == Owner::Ours;
	}

	std::string Install(const Paths& p, const std::string& shim, const std::string& dll)
	{
		if (p.dll.empty() || p.dxvk.empty() || p.conf.empty())
			return "not offered here (64-bit Garry's Mod only)";
		if (DllOwner(p.dll) == Owner::Other)
			return "another d3d9.dll is already next to gmod.exe (ReShade, or a DXVK of your own?): left alone";
		if (DxvkOwner(p.dxvk) == Owner::Other)
			return "a dxvk_d3d9.dll that isn't the pack's is next to gmod.exe: left alone";
		bool wrote = false;
		if (DxvkOwner(p.dxvk) == Owner::None)
		{
			if (Sha256(dll.data(), dll.size()) != kDllSha256)
				return "the pack's copy of DXVK doesn't match its checksum: not installed";
			if (!WriteNew(p.dxvk, dll))
				return "couldn't write dxvk_d3d9.dll next to gmod.exe (" + Win32Error(GetLastError()) + ")";
			wrote = true;
		}
		// d3d9.dll last: until it is there, the game doesn't see any of this.
		const std::string had = ReadAll(p.dll, 64u * 1024 * 1024);
		if (had != shim)
		{
			if (!LooksLikeShim(shim.data(), shim.size()))
				return "the pack's d3d9.dll shim is missing from this build: not installed";
			if (!had.empty())
			{
				// An older shim, or DXVK as d3d9.dll (a build before the shim): replaced,
				// unless it's the running game's (then at the next turn-on, or next start's apply).
				if (!DeleteFileW(p.dll.c_str()) && !MoveFileExW(p.dll.c_str(), p.aside.c_str(), DllOwner(p.aside) == Owner::Ours ? MOVEFILE_REPLACE_EXISTING : 0))
					return LooksLikeShim(had.data(), had.size()) ? "already" : "couldn't replace d3d9.dll (" + Win32Error(GetLastError()) + ")";
			}
			if (!WriteNew(p.dll, shim))
				return "couldn't write d3d9.dll next to gmod.exe (" + Win32Error(GetLastError()) + ")";
			wrote = true;
		}
		// The conf only beside files that are ours; someone's own conf stays as it is.
		if (ConfOwner(p.conf) == Owner::None)
			wrote = WriteNew(p.conf, ConfText()) || wrote;
		return wrote ? "installed" : "already";
	}

	namespace
	{
		// One of ours out: deleted, or (the running game's, which Windows won't
		// delete) renamed to `aside`, replacing only a set-aside copy of ours.
		// "" when it went, else what happened.
		std::string TakeOut(const std::wstring& path, const std::wstring& aside, Owner (*owner)(const std::wstring&), const char* name)
		{
			if (DeleteFileW(path.c_str()))
				return std::string();
			const DWORD why = GetLastError();
			const Owner a = owner(aside);
			if (a == Owner::Other)
				return std::string(name) + " is in use and its set-aside name isn't free: left in place (" + Win32Error(why) + ")";
			if (MoveFileExW(path.c_str(), aside.c_str(), a == Owner::Ours ? MOVEFILE_REPLACE_EXISTING : 0))
				return "set aside";
			return std::string("couldn't remove ") + name + " (" + Win32Error(GetLastError()) + ")";
		}
	}

	std::string Remove(const Paths& p)
	{
		if (p.dll.empty() || p.dxvk.empty() || p.conf.empty())
			return "nothing";
		std::string said;
		bool any = false, setAside = false;
		auto note = [&](const std::string& r) {
			if (r == "set aside")
				setAside = true;
			else if (!r.empty() && said.empty())
				said = r;
		};
		// d3d9.dll first: with it gone the game no longer loads the rest.
		const Owner shim = DllOwner(p.dll);
		if (shim == Owner::Ours)
		{
			any = true;
			note(TakeOut(p.dll, p.aside, DllOwner, "d3d9.dll"));
		}
		else if (shim == Owner::Other)
			said = "another d3d9.dll is next to gmod.exe: left alone";
		if (DxvkOwner(p.dxvk) == Owner::Ours)
		{
			any = true;
			note(TakeOut(p.dxvk, p.dxvkAside, DxvkOwner, "dxvk_d3d9.dll"));
		}
		if (ConfOwner(p.conf) == Owner::Ours)
		{
			any = true;
			if (!DeleteFileW(p.conf.c_str()) && said.empty())
				said = "couldn't remove dxvk.conf (" + Win32Error(GetLastError()) + ")";
		}
		if (!said.empty())
			return said;
		if (setAside)
			return "set aside";
		return any ? "removed" : "nothing";
	}

	bool Sweep(const Paths& p)
	{
		if (p.aside.empty() || p.dxvkAside.empty())
			return false;
		for (const std::wstring* f : { &p.dll, &p.dxvk, &p.conf })
			DeleteFileW((*f + L".meowy-tmp").c_str());
		bool any = false;
		if (DllOwner(p.aside) == Owner::Ours && DeleteFileW(p.aside.c_str()))
			any = true;
		if (DxvkOwner(p.dxvkAside) == Owner::Ours && DeleteFileW(p.dxvkAside.c_str()))
			any = true;
		return any;
	}

	Loaded LoadedD3d9()
	{
		static Loaded known = Loaded::NotYet;
		if (known != Loaded::NotYet)
			return known;
		HMODULE m = GetModuleHandleW(L"d3d9.dll");
		if (!m)
			return Loaded::NotYet;
		// The pack's shim: what it chose (dxvk_d3d9.dll, or Windows' own).
		using BackendFn = HMODULE(WINAPI*)();
		if (const auto backend = reinterpret_cast<BackendFn>(GetProcAddress(m, "MeowyDxvkBackend")))
		{
			m = backend();
			if (!m)
				return known = Loaded::Other;
		}
		wchar_t buf[MAX_PATH * 2];
		const DWORD n = GetModuleFileNameW(m, buf, MAX_PATH * 2);
		if (n == 0 || n >= MAX_PATH * 2)
			return known = Loaded::Other;
		const std::wstring path(buf, n);
		wchar_t sys[MAX_PATH];
		const UINT s = GetSystemDirectoryW(sys, MAX_PATH);
		wchar_t wow[MAX_PATH];
		const UINT w = GetSystemWow64DirectoryW(wow, MAX_PATH);
		const std::wstring dir = Lower(path.substr(0, path.find_last_of(L"\\/")));
		if ((s && s < MAX_PATH && dir == Lower(std::wstring(sys, s))) || (w && w < MAX_PATH && dir == Lower(std::wstring(wow, w))))
			return known = Loaded::Windows;
		const std::string bytes = ReadAll(path, 64u * 1024 * 1024);
		if (!LooksLikeDxvk(bytes.data(), bytes.size()))
			return known = Loaded::Other;
		return known = Sha256(bytes.data(), bytes.size()) == kDllSha256 ? Loaded::Ours : Loaded::OtherDxvk;
	}

	bool ShimLoaded()
	{
		const HMODULE m = GetModuleHandleW(L"d3d9.dll");
		return m && GetProcAddress(m, "MeowyDxvkBackend") != nullptr;
	}

	Paths PathsFor(const std::wstring& exePath)
	{
		Paths p;
#ifdef _WIN64
		const std::wstring lower = Lower(exePath);
		const std::wstring tail = L"\\bin\\win64\\gmod.exe";
		if (lower.size() <= tail.size() || lower.compare(lower.size() - tail.size(), tail.size(), tail) != 0)
			return p;
		const std::wstring exeDir = exePath.substr(0, exePath.size() - std::wstring(L"\\gmod.exe").size());
		const std::wstring root = exePath.substr(0, exePath.size() - tail.size());
		p.dll = exeDir + L"\\d3d9.dll";
		p.aside = exeDir + L"\\d3d9.meowy-off";
		p.dxvk = exeDir + L"\\dxvk_d3d9.dll";
		p.dxvkAside = exeDir + L"\\dxvk_d3d9.meowy-off";
		p.conf = root + L"\\dxvk.conf";
#else
		(void)exePath;
#endif
		return p;
	}

	// The few Vulkan types this needs, as vulkan_core.h has them.
	namespace vk
	{
		using Instance = void*;
		using PhysicalDevice = void*;
		using Result = int;
		struct ApplicationInfo
		{
			unsigned sType;
			const void* pNext;
			const char* pApplicationName;
			unsigned applicationVersion;
			const char* pEngineName;
			unsigned engineVersion;
			unsigned apiVersion;
		};
		struct InstanceCreateInfo
		{
			unsigned sType;
			const void* pNext;
			unsigned flags;
			const ApplicationInfo* pApplicationInfo;
			unsigned enabledLayerCount;
			const char* const* ppEnabledLayerNames;
			unsigned enabledExtensionCount;
			const char* const* ppEnabledExtensionNames;
		};
		using Void = void(__stdcall*)();
		using GetInstanceProcAddr = Void(__stdcall*)(Instance, const char*);
		using CreateInstance = Result(__stdcall*)(const InstanceCreateInfo*, const void*, Instance*);
		using DestroyInstance = void(__stdcall*)(Instance, const void*);
		using EnumeratePhysicalDevices = Result(__stdcall*)(Instance, unsigned*, PhysicalDevice*);
		using GetPhysicalDeviceProperties = void(__stdcall*)(PhysicalDevice, void*);
		constexpr unsigned Version(unsigned major, unsigned minor) { return (major << 22) | (minor << 12); }
		// VkPhysicalDeviceProperties: apiVersion, driverVersion, vendorID, deviceID,
		// deviceType (4 bytes each), then deviceName[256]; 824 bytes in all.
		constexpr size_t kPropsSize = 1024;
		constexpr unsigned kDiscrete = 2;
	}

	bool VulkanReady(std::string& what)
	{
		HMODULE lib = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!lib)
		{
			what = "no Vulkan driver on this PC (vulkan-1.dll)";
			return false;
		}
		const auto gipa = reinterpret_cast<vk::GetInstanceProcAddr>(GetProcAddress(lib, "vkGetInstanceProcAddr"));
		const auto create = gipa ? reinterpret_cast<vk::CreateInstance>(gipa(nullptr, "vkCreateInstance")) : nullptr;
		bool ok = false;
		what = "Vulkan couldn't start";
		vk::ApplicationInfo app = { 0 /* APPLICATION_INFO */, nullptr, "Meowy Client Pack", 1, "Meowy Client Pack", 1, vk::Version(1, 3) };
		vk::InstanceCreateInfo info = { 1 /* INSTANCE_CREATE_INFO */, nullptr, 0, &app, 0, nullptr, 0, nullptr };
		vk::Instance inst = nullptr;
		if (create && create(&info, nullptr, &inst) == 0 && inst)
		{
			const auto destroy = reinterpret_cast<vk::DestroyInstance>(gipa(inst, "vkDestroyInstance"));
			const auto enumerate = reinterpret_cast<vk::EnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
			const auto props = reinterpret_cast<vk::GetPhysicalDeviceProperties>(gipa(inst, "vkGetPhysicalDeviceProperties"));
			unsigned count = 0;
			if (enumerate && props && enumerate(inst, &count, nullptr) == 0 && count > 0 && count <= 64)
			{
				std::vector<vk::PhysicalDevice> devices(count);
				// VK_INCOMPLETE (5) still fills what it can.
				const vk::Result r = enumerate(inst, &count, devices.data());
				std::string best, older;
				bool bestDiscrete = false;
				for (unsigned i = 0; (r == 0 || r == 5) && i < count; ++i)
				{
					alignas(8) unsigned char buf[vk::kPropsSize] = {};
					props(devices[i], buf);
					unsigned api = 0, type = 0;
					std::memcpy(&api, buf, 4);
					std::memcpy(&type, buf + 16, 4);
					const char* name = reinterpret_cast<const char*>(buf + 20);
					const std::string n(name, strnlen(name, 256));
					if (api >= vk::Version(1, 3))
					{
						if (best.empty() || (type == vk::kDiscrete && !bestDiscrete))
						{
							best = n;
							bestDiscrete = type == vk::kDiscrete;
						}
					}
					else if (older.empty())
						older = n;
				}
				ok = !best.empty();
				what = ok ? best : older.empty() ? "no Vulkan device" : older + " has Vulkan older than 1.3, which DXVK needs";
			}
			else
				what = "no Vulkan device";
			if (destroy)
				destroy(inst, nullptr);
		}
		FreeLibrary(lib);
		return ok;
	}
}

#else

namespace dxvk
{
	std::string Sha256(const void*, size_t) { return std::string(); }
	std::string Unpack(const void*, size_t) { return std::string(); }
	Owner DllOwner(const std::wstring&) { return Owner::None; }
	Owner DxvkOwner(const std::wstring&) { return Owner::None; }
	bool Installed(const Paths&) { return false; }
	bool ShimLoaded() { return false; }
	Owner ConfOwner(const std::wstring&) { return Owner::None; }
	std::string Install(const Paths&, const std::string&, const std::string&) { return "unsupported"; }
	std::string Remove(const Paths&) { return "nothing"; }
	bool Sweep(const Paths&) { return false; }
	Loaded LoadedD3d9() { return Loaded::NotYet; }
	bool VulkanReady(std::string& what) { what = "unsupported"; return false; }
	Paths PathsFor(const std::wstring&) { return Paths(); }
}

#endif
