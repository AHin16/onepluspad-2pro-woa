#pragma once
// 通用驱动层异构超大核智能调度器（零 STL、零堆分配、可复用于 D3D11/D3D12 驱动）
// 动态通过 Windows GetSystemCpuSetInformation 识别 Prime 超大核（最高 EfficiencyClass），
// 将活跃 3D 进程的主逻辑线程与渲染提交线程自动隔离并引导至各自独享的超大核，
// 将辅助/后台/缓存落盘线程软偏置至性能核集群，减少跨簇 L2 缓存污染与频率抖动。

#include <windows.h>
#include <tlhelp32.h>
#include <stdint.h>

namespace a830_sched {

using PFN_GetSystemCpuSetInformation   = BOOL(WINAPI *)(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
using PFN_SetThreadSelectedCpuSets     = BOOL(WINAPI *)(HANDLE, const ULONG *, ULONG);
using PFN_GetThreadDescription         = HRESULT(WINAPI *)(HANDLE, PWSTR *);
using PFN_GetRegisteredRawInputDevices = UINT(WINAPI *)(PRAWINPUTDEVICE, PUINT, UINT);
using PFN_RegisterRawInputDevices      = BOOL(WINAPI *)(PCRAWINPUTDEVICE, UINT, UINT);
using PFN_GetClassNameW                = int(WINAPI *)(HWND, LPWSTR, int);

struct Topology {
    bool initialized;
    bool hetero;
    ULONG prime_sets[16];
    BYTE  prime_lps[16];
    ULONG prime_count;
    ULONG perf_sets[64];
    ULONG perf_count;
};

struct State {
    CRITICAL_SECTION lock;
    volatile LONG lock_init;
    int device_refs;
    bool eligible;
    bool eligible_checked;
    bool bigcore_enabled;
    bool winkey_enabled;
    bool running;
    volatile LONG started;
    HANDLE stop_event;
    HANDLE thread;
    Topology topo;
    volatile LONG present_frames;
    volatile LONG draw_calls;
    volatile LONG last_present_tid;
    volatile LONG last_draw_tid;
};

inline State &state() {
    static State s{};
    return s;
}

inline void ensure_lock() {
    auto &s = state();
    LONG v = InterlockedCompareExchange(&s.lock_init, 1, 0);
    if (v == 0) {
        InitializeCriticalSection(&s.lock);
        InterlockedExchange(&s.lock_init, 2);
    } else {
        while (InterlockedCompareExchange(&s.lock_init, 2, 2) != 2) Sleep(0);
    }
}

inline bool is_excluded_process() {
    WCHAR path[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return true;
    const WCHAR *base = path;
    for (DWORD i = 0; i < n; i++) if (path[i] == L'\\' || path[i] == L'/') base = path + i + 1;

    static const WCHAR *const kExcluded[] = {
        L"dwm.exe", L"explorer.exe", L"shellexperiencehost.exe",
        L"startmenuexperiencehost.exe", L"searchhost.exe", L"searchapp.exe",
        L"textinputhost.exe", L"applicationframehost.exe", L"lockapp.exe",
        L"logonui.exe", L"csrss.exe", L"sihost.exe", L"taskmgr.exe",
        L"svchost.exe", L"runtimebroker.exe", L"systemsettings.exe",
        L"msedge.exe", L"msedgewebview2.exe", L"chrome.exe", L"firefox.exe",
        L"code.exe", L"windowsterminal.exe", L"conhost.exe", L"powershell.exe",
        L"pwsh.exe", L"cmd.exe", L"erhaifps.exe", L"steam.exe",
        L"steamwebhelper.exe", L"epicwebhelper.exe", L"wps.exe",
        L"snippingtool.exe", L"screenclippinghost.exe", L"widgets.exe"
    };
    for (size_t i = 0; i < sizeof(kExcluded) / sizeof(kExcluded[0]); i++) {
        if (_wcsicmp(base, kExcluded[i]) == 0) return true;
    }
    return false;
}

inline void detect_topology(Topology &t) {
    if (t.initialized) return;
    t.initialized = true;
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (!k32) return;
    auto pGetCpuSets = reinterpret_cast<PFN_GetSystemCpuSetInformation>(
        GetProcAddress(k32, "GetSystemCpuSetInformation"));
    if (!pGetCpuSets) return;

    ULONG len = 0;
    pGetCpuSets(nullptr, 0, &len, nullptr, 0);
    if (!len || len > 32768) return;
    BYTE *buf = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, len));
    if (!buf) return;
    BOOL ok = pGetCpuSets(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf), len, &len, nullptr, 0);
    if (!ok) { HeapFree(GetProcessHeap(), 0, buf); return; }

    struct Entry { ULONG id; BYTE lp; BYTE eff; };
    Entry entries[64]{};
    ULONG count = 0;
    BYTE min_eff = 255, max_eff = 0;
    ULONG off = 0;
    while (off < len && count < 64) {
        auto *info = reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf + off);
        // 绝不过滤 CpuSet.Parked：Windows 空闲时会动态暂停 Core 7，一旦绑定活跃线程内核会瞬间唤醒；
        // 若初始化瞬间跳过 Parked 核，会导致第二颗 4.32GHz 超大核整局游戏被永久封杀！
        if (info->Type == CpuSetInformation && info->CpuSet.Group == 0) {
            BYTE eff = info->CpuSet.EfficiencyClass;
            if (eff < min_eff) min_eff = eff;
            if (eff > max_eff) max_eff = eff;
            entries[count++] = {info->CpuSet.Id, info->CpuSet.LogicalProcessorIndex, eff};
        }
        if (!info->Size) break;
        off += info->Size;
    }
    HeapFree(GetProcessHeap(), 0, buf);
    if (count < 4 || max_eff <= min_eff) return;

    for (ULONG i = 0; i < count; i++) {
        if (entries[i].eff == max_eff) {
            if (t.prime_count < 16) {
                t.prime_sets[t.prime_count] = entries[i].id;
                t.prime_lps[t.prime_count]  = entries[i].lp;
                t.prime_count++;
            }
        } else {
            if (t.perf_count < 64) {
                t.perf_sets[t.perf_count++] = entries[i].id;
            }
        }
    }
    t.hetero = (t.prime_count > 0 && t.perf_count > 0);
}

inline void pin_current_thread_to_perf() {
    auto &s = state();
    if (!s.topo.hetero || !s.topo.perf_count) return;
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto pSetSets = k32 ? reinterpret_cast<PFN_SetThreadSelectedCpuSets>(
        GetProcAddress(k32, "SetThreadSelectedCpuSets")) : nullptr;
    if (pSetSets) {
        pSetSets(GetCurrentThread(), s.topo.perf_sets, s.topo.perf_count);
    }
}

inline ULONGLONG ft_to_u64(const FILETIME &ft) {
    return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

struct ThreadCpuSample { DWORD tid; ULONGLONG cpu; };

inline ULONGLONG find_prev_cpu(const ThreadCpuSample *arr, UINT count, DWORD tid, bool &found) {
    for (UINT i = 0; i < count; i++) {
        if (arr[i].tid == tid) { found = true; return arr[i].cpu; }
    }
    found = false;
    return 0;
}

inline void unlock_raw_input_winkey() {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (!u32) return;
    auto pGetRaw = reinterpret_cast<PFN_GetRegisteredRawInputDevices>(
        GetProcAddress(u32, "GetRegisteredRawInputDevices"));
    auto pRegRaw = reinterpret_cast<PFN_RegisterRawInputDevices>(
        GetProcAddress(u32, "RegisterRawInputDevices"));
    auto pGetCls = reinterpret_cast<PFN_GetClassNameW>(
        GetProcAddress(u32, "GetClassNameW"));
    if (!pGetRaw || !pRegRaw) return;

    UINT n = 0;
    if (pGetRaw(nullptr, &n, sizeof(RAWINPUTDEVICE)) != 0 || n == 0) return;
    if (n > 64) n = 64;
    RAWINPUTDEVICE devs[64]{};
    UINT got = pGetRaw(devs, &n, sizeof(RAWINPUTDEVICE));
    if (got == static_cast<UINT>(-1) || got == 0) return;

    constexpr DWORD kRidevRemove    = 0x00000001u;
    constexpr DWORD kRidevNoLegacy  = 0x00000030u;
    constexpr DWORD kRidevNoHotkeys = 0x00000200u;
    constexpr DWORD kRidevAppKeys   = 0x00000400u;

    for (UINT i = 0; i < got; i++) {
        if (devs[i].usUsagePage != 0x01 || devs[i].usUsage != 0x06) continue;
        if (devs[i].dwFlags & kRidevRemove) continue;

        bool isDiEmWin = false;
        if (pGetCls && devs[i].hwndTarget) {
            WCHAR cls[32]{};
            int clen = pGetCls(devs[i].hwndTarget, cls, 32);
            if (clen == 7 && _wcsicmp(cls, L"DIEmWin") == 0) {
                isDiEmWin = true;
            }
        }

        // DirectInput8 (DIEmWin) 窗口仅通过 WM_INPUT 取键，剥离 NOHOTKEYS|NOLEGACY|APPKEYS 等价于解除
        // DISCL_NOWINKEY 并降为非独占键盘；普通原生 RawInput 游戏仅剥离 NOHOTKEYS，避免影响旧消息行为。
        DWORD stripMask = isDiEmWin
            ? (kRidevNoHotkeys | kRidevNoLegacy | kRidevAppKeys)
            : kRidevNoHotkeys;
        if ((devs[i].dwFlags & stripMask) != 0) {
            RAWINPUTDEVICE patched = devs[i];
            patched.dwFlags &= ~stripMask;
            pRegRaw(&patched, 1, sizeof(RAWINPUTDEVICE));
        }
    }
}

inline DWORD WINAPI sched_worker_proc(LPVOID) {
    auto &s = state();
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto pSetSets = k32 ? reinterpret_cast<PFN_SetThreadSelectedCpuSets>(
        GetProcAddress(k32, "SetThreadSelectedCpuSets")) : nullptr;
    auto pGetDesc = k32 ? reinterpret_cast<PFN_GetThreadDescription>(
        GetProcAddress(k32, "GetThreadDescription")) : nullptr;
    const bool doBigCore = s.bigcore_enabled && s.topo.hetero && (pSetSets != nullptr);
    const bool doWinKey  = s.winkey_enabled;
    if (!doBigCore && !doWinKey) return 0;

    if (doBigCore) {
        pSetSets(GetCurrentThread(), s.topo.perf_sets, s.topo.perf_count);
    }
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);

    const DWORD myPid = GetCurrentProcessId();
    const DWORD selfTid = GetCurrentThreadId();
    const bool hasTwoPrimes = doBigCore && s.topo.prime_count >= 2;
    const ULONG prime0Set = doBigCore ? s.topo.prime_sets[0] : 0;
    const BYTE  prime0Lp  = doBigCore ? s.topo.prime_lps[0]  : 0;
    const ULONG prime1Set = hasTwoPrimes ? s.topo.prime_sets[1] : 0;
    const BYTE  prime1Lp  = hasTwoPrimes ? s.topo.prime_lps[1]  : 0;

    constexpr UINT MAX_TH = 512;
    ThreadCpuSample prevArr[MAX_TH]{};
    ThreadCpuSample currArr[MAX_TH]{};
    UINT prevCnt = 0;

    DWORD slot0Tid = 0, slot1Tid = 0;
    DWORD slot0Cand = 0, slot1Cand = 0;
    int steadyRounds = 0;
    int schedTicks = 0;

    if (doWinKey) unlock_raw_input_winkey();

    for (;;) {
        if (WaitForSingleObject(s.stop_event, 500) != WAIT_TIMEOUT) break;

        if (doWinKey) unlock_raw_input_winkey();

        if (!doBigCore) continue;
        if (InterlockedCompareExchange(&s.draw_calls, 0, 0) < 30) continue;
        int needTicks = (steadyRounds >= 12) ? 7 : 3;
        if (++schedTicks < needTicks) continue;
        schedTicks = 0;

        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) continue;

        DWORD drawTid = static_cast<DWORD>(InterlockedCompareExchange(&s.last_draw_tid, 0, 0));
        DWORD presTid = static_cast<DWORD>(InterlockedCompareExchange(&s.last_present_tid, 0, 0));

        DWORD top1Tid = 0, top2Tid = 0;
        ULONGLONG top1Delta = 0, top2Delta = 0;
        ULONGLONG slot0Delta = 0, slot1Delta = 0;
        ULONGLONG drawDelta = 0, presDelta = 0;
        UINT currCnt = 0;

        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) {
            do {
                if (te.th32OwnerProcessID != myPid || te.th32ThreadID == selfTid) continue;
                HANDLE th = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | THREAD_SET_LIMITED_INFORMATION |
                                       THREAD_SET_INFORMATION, FALSE, te.th32ThreadID);
                if (!th) continue;

                FILETIME c{}, e{}, kt{}, ut{};
                ULONGLONG total = 0;
                if (GetThreadTimes(th, &c, &e, &kt, &ut)) total = ft_to_u64(kt) + ft_to_u64(ut);
                if (currCnt < MAX_TH) currArr[currCnt++] = {te.th32ThreadID, total};
                bool foundPrev = false;
                ULONGLONG prev = find_prev_cpu(prevArr, prevCnt, te.th32ThreadID, foundPrev);
                ULONGLONG delta = (foundPrev && total >= prev) ? (total - prev) : 0;

                bool isBgNamed = false;
                if (pGetDesc) {
                    PWSTR desc = nullptr;
                    if (SUCCEEDED(pGetDesc(th, &desc)) && desc && desc[0]) {
                        if (wcsncmp(desc, L"disk$", 5) == 0 || wcsncmp(desc, L"shader", 6) == 0 ||
                            wcsncmp(desc, L"dxvk-shader", 11) == 0 || wcsncmp(desc, L"u_queue", 7) == 0) {
                            isBgNamed = true;
                            pSetSets(th, s.topo.perf_sets, s.topo.perf_count);
                            SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
                        }
                    }
                    if (desc) LocalFree(desc);
                }

                if (!isBgNamed) {
                    if (te.th32ThreadID == slot0Tid) slot0Delta = delta;
                    if (te.th32ThreadID == slot1Tid) slot1Delta = delta;
                    if (te.th32ThreadID == drawTid)  drawDelta  = delta;
                    if (te.th32ThreadID == presTid)  presDelta  = delta;

                    if (te.th32ThreadID != slot0Tid && te.th32ThreadID != slot1Tid) {
                        int pr = GetThreadPriority(th);
                        if (pr != THREAD_PRIORITY_ERROR_RETURN && pr <= THREAD_PRIORITY_IDLE && delta > 50000ULL) {
                            SetThreadPriority(th, THREAD_PRIORITY_NORMAL);
                        }
                    }

                    if (delta > top1Delta) {
                        top2Delta = top1Delta; top2Tid = top1Tid;
                        top1Delta = delta;     top1Tid = te.th32ThreadID;
                    } else if (delta > top2Delta) {
                        top2Delta = delta;     top2Tid = te.th32ThreadID;
                    }

                    if (te.th32ThreadID == slot0Tid) {
                        pSetSets(th, &prime0Set, 1);
                        SetThreadIdealProcessor(th, prime0Lp);
                    } else if (hasTwoPrimes && te.th32ThreadID == slot1Tid) {
                        pSetSets(th, &prime1Set, 1);
                        SetThreadIdealProcessor(th, prime1Lp);
                    } else if (slot0Tid != 0) {
                        pSetSets(th, s.topo.perf_sets, s.topo.perf_count);
                    }
                }
                CloseHandle(th);
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);

        prevCnt = currCnt;
        for (UINT i = 0; i < currCnt; i++) prevArr[i] = currArr[i];

        DWORD want0 = top1Tid;
        ULONGLONG want0Delta = top1Delta;
        bool doSwitch0 = want0 && want0Delta >= 1200000ULL && want0 != slot0Tid &&
                         (slot0Tid == 0 || want0Delta > slot0Delta + slot0Delta / 2);
        if (doSwitch0 && slot0Tid != 0) {
            if (slot0Cand != want0) { slot0Cand = want0; doSwitch0 = false; }
        }
        if (!doSwitch0 && want0 == slot0Tid) slot0Cand = 0;

        if (doSwitch0) {
            slot0Cand = 0;
            if (slot0Tid) {
                HANDLE oldTh = OpenThread(THREAD_SET_LIMITED_INFORMATION | THREAD_SET_INFORMATION, FALSE, slot0Tid);
                if (oldTh) {
                    pSetSets(oldTh, s.topo.perf_sets, s.topo.perf_count);
                    SetThreadPriority(oldTh, THREAD_PRIORITY_NORMAL);
                    CloseHandle(oldTh);
                }
            }
            HANDLE th = OpenThread(THREAD_SET_LIMITED_INFORMATION | THREAD_SET_INFORMATION, FALSE, want0);
            if (th) {
                pSetSets(th, &prime0Set, 1);
                SetThreadIdealProcessor(th, prime0Lp);
                SetThreadPriority(th, THREAD_PRIORITY_ABOVE_NORMAL);
                CloseHandle(th);
                if (slot1Tid == want0) slot1Tid = 0;
                slot0Tid = want0;
                steadyRounds = 0;
            }
        } else if (slot0Tid != 0) {
            steadyRounds++;
        }

        if (hasTwoPrimes && slot0Tid != 0) {
            DWORD want1 = 0;
            ULONGLONG want1Delta = 0;
            DWORD cand = (top1Tid != slot0Tid) ? top1Tid : top2Tid;
            ULONGLONG cDelta = (top1Tid != slot0Tid) ? top1Delta : top2Delta;
            if (drawTid && drawTid != slot0Tid && drawDelta >= 600000ULL && drawDelta * 2 >= cDelta) {
                want1 = drawTid; want1Delta = drawDelta;
            } else if (cand && cand != slot0Tid && cDelta >= 600000ULL) {
                want1 = cand; want1Delta = cDelta;
            } else if (presTid && presTid != slot0Tid && presDelta >= 600000ULL) {
                want1 = presTid; want1Delta = presDelta;
            }

            bool slot1Idle = (slot1Tid == 0 || slot1Delta < 200000ULL);
            bool doSwitch1 = want1 && want1 != slot1Tid &&
                             (slot1Idle || want1 == drawTid || want1Delta > slot1Delta + slot1Delta / 2);
            if (doSwitch1 && !slot1Idle && want1 != drawTid) {
                if (slot1Cand != want1) { slot1Cand = want1; doSwitch1 = false; }
            }
            if (!doSwitch1 && want1 == slot1Tid) slot1Cand = 0;

            if (doSwitch1) {
                slot1Cand = 0;
                if (slot1Tid) {
                    HANDLE oldTh = OpenThread(THREAD_SET_LIMITED_INFORMATION | THREAD_SET_INFORMATION, FALSE, slot1Tid);
                    if (oldTh) {
                        pSetSets(oldTh, s.topo.perf_sets, s.topo.perf_count);
                        SetThreadPriority(oldTh, THREAD_PRIORITY_NORMAL);
                        CloseHandle(oldTh);
                    }
                }
                HANDLE th = OpenThread(THREAD_SET_LIMITED_INFORMATION | THREAD_SET_INFORMATION, FALSE, want1);
                if (th) {
                    pSetSets(th, &prime1Set, 1);
                    SetThreadIdealProcessor(th, prime1Lp);
                    SetThreadPriority(th, THREAD_PRIORITY_ABOVE_NORMAL);
                    CloseHandle(th);
                    slot1Tid = want1;
                }
            }
        }
    }
    return 0;
}

inline void acquire() {
    ensure_lock();
    auto &s = state();
    EnterCriticalSection(&s.lock);
    s.device_refs++;
    if (!s.eligible_checked) {
        s.eligible_checked = true;
        if (!is_excluded_process()) {
            char env[16]{};
            bool noBigCore = (GetEnvironmentVariableA("A830_NO_BIGCORE_SCHED", env, sizeof(env)) > 0 && env[0] == '1');
            bool noWinKey  = (GetEnvironmentVariableA("A830_NO_WINKEY_UNLOCK", env, sizeof(env)) > 0 && env[0] == '1');
            if (!noBigCore) detect_topology(s.topo);
            s.bigcore_enabled = (!noBigCore && s.topo.hetero);
            s.winkey_enabled  = !noWinKey;
            s.eligible        = (s.bigcore_enabled || s.winkey_enabled);
        }
    }
    LeaveCriticalSection(&s.lock);
}

inline void on_draw() {
    auto &s = state();
    if (!s.eligible) return;
    LONG tid = static_cast<LONG>(GetCurrentThreadId());
    if (s.last_draw_tid != tid) InterlockedExchange(&s.last_draw_tid, tid);
    if (s.draw_calls < 1000) InterlockedIncrement(&s.draw_calls);
}

inline void on_present() {
    auto &s = state();
    if (!s.eligible) return;
    LONG tid = static_cast<LONG>(GetCurrentThreadId());
    if (s.last_present_tid != tid) InterlockedExchange(&s.last_present_tid, tid);
    if (s.started) return;
    LONG f = InterlockedIncrement(&s.present_frames);
    if (f >= 15) {
        EnterCriticalSection(&s.lock);
        if (!s.running && s.device_refs > 0 && s.eligible) {
            s.stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (s.stop_event) {
                s.thread = CreateThread(nullptr, 0, sched_worker_proc, nullptr, 0, nullptr);
                if (s.thread) {
                    s.running = true;
                    InterlockedExchange(&s.started, 1);
                } else {
                    CloseHandle(s.stop_event);
                    s.stop_event = nullptr;
                }
            }
        }
        LeaveCriticalSection(&s.lock);
    }
}

inline void release() {
    auto &s = state();
    if (InterlockedCompareExchange(&s.lock_init, 2, 2) != 2) return;
    HANDLE th = nullptr;
    HANDLE ev = nullptr;
    EnterCriticalSection(&s.lock);
    if (s.device_refs > 0) s.device_refs--;
    if (s.device_refs == 0 && s.running) {
        s.running = false;
        InterlockedExchange(&s.started, 0);
        th = s.thread;     s.thread = nullptr;
        ev = s.stop_event; s.stop_event = nullptr;
        InterlockedExchange(&s.present_frames, 0);
        InterlockedExchange(&s.draw_calls, 0);
    }
    LeaveCriticalSection(&s.lock);
    if (ev) SetEvent(ev);
    if (th) {
        WaitForSingleObject(th, 1500);
        CloseHandle(th);
    }
    if (ev) CloseHandle(ev);
}

} // namespace a830_sched
