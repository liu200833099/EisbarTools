#include "PerfSampler.h"

#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace omnitool::perf {

namespace {

uint64_t fileTimeToU64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

std::string wideToUtf8(const wchar_t* ptr, size_t len) {
    if (!ptr || len == 0) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, ptr, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ptr, static_cast<int>(len), out.data(), needed, nullptr, nullptr);
    return out;
}

using FnK32GetPerformanceInfo = BOOL(WINAPI*)(void* buf, DWORD cb);
using FnNtQuerySystemInformation = NTSTATUS(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

// 完整版 SYSTEM_PROCESS_INFORMATION（仅用于读取 PrivatePageCount / WorkingSetSize，完全无需 OpenProcess）
struct FullSystemProcessInfo {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UNICODE_STRING ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivatePageCount;
};

} // namespace

bool PerfSampler::sampleOnce(PerfSample& out) {
    out = PerfSample{};
    out.timestamp_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    // 1. CPU 差分采样（GetSystemTimes，零 PerformanceCounter 依赖）
    FILETIME ftIdle = {}, ftKernel = {}, ftUser = {};
    if (GetSystemTimes(&ftIdle, &ftKernel, &ftUser)) {
        uint64_t idle = fileTimeToU64(ftIdle);
        uint64_t kernel = fileTimeToU64(ftKernel);
        uint64_t user = fileTimeToU64(ftUser);
        if (has_last_times_) {
            uint64_t dIdle = idle - last_idle_;
            uint64_t dTotal = (kernel - last_kernel_) + (user - last_user_);
            if (dTotal > 0 && dTotal >= dIdle) {
                out.cpu_percent = static_cast<double>(dTotal - dIdle) * 100.0 / static_cast<double>(dTotal);
            }
        }
        last_idle_ = idle;
        last_kernel_ = kernel;
        last_user_ = user;
        has_last_times_ = true;
    }

    // 2. K32GetPerformanceInfo 144 字节缓冲自适应偏移解析（兼容 Win11 26300 104B 结构体）
    bool okPerf = false;
    if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
        auto fn = reinterpret_cast<FnK32GetPerformanceInfo>(GetProcAddress(k32, "K32GetPerformanceInfo"));
        if (fn) {
            alignas(8) uint8_t buf[144] = {};
            if (fn(buf, sizeof(buf))) {
                auto readU64 = [&](size_t off) {
                    uint64_t v = 0;
                    std::memcpy(&v, buf + off, sizeof(v));
                    return v;
                };
                auto readU32 = [&](size_t off) {
                    uint32_t v = 0;
                    std::memcpy(&v, buf + off, sizeof(v));
                    return v;
                };
                uint64_t pageSize = readU32(80);
                if (pageSize == 0) pageSize = 4096;
                out.commit_used_bytes = readU64(8) * pageSize;
                out.commit_limit_bytes = readU64(16) * pageSize;
                out.physical_total_bytes = readU64(32) * pageSize;
                out.physical_avail_bytes = readU64(40) * pageSize;
                out.kernel_paged_bytes = readU64(64) * pageSize;
                out.kernel_nonpaged_bytes = readU64(72) * pageSize;

                uint32_t dw88 = readU32(88);
                uint32_t dw92 = readU32(92);
                if (dw88 > dw92) {
                    out.handle_count = dw88;
                    out.process_count = dw92;
                } else {
                    out.process_count = dw88;
                    out.handle_count = 0;
                }
                okPerf = true;
            }
        }
    }

    // 兜底：GlobalMemoryStatusEx
    if (!okPerf) {
        MEMORYSTATUSEX ms = {};
        ms.dwLength = sizeof(ms);
        if (!GlobalMemoryStatusEx(&ms)) return false;
        out.physical_total_bytes = ms.ullTotalPhys;
        out.physical_avail_bytes = ms.ullAvailPhys;
        out.commit_limit_bytes = ms.ullTotalPageFile;
        out.commit_used_bytes = ms.ullTotalPageFile - ms.ullAvailPageFile;
    }

    return true;
}

std::vector<ProcessCommitEntry> PerfSampler::captureTopProcesses(size_t topN) {
    std::vector<ProcessCommitEntry> result;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return result;
    auto fn = reinterpret_cast<FnNtQuerySystemInformation>(GetProcAddress(ntdll, "NtQuerySystemInformation"));
    if (!fn) return result;

    ULONG bufSize = 512 * 1024;
    std::vector<uint8_t> buf;
    for (int attempt = 0; attempt < 5; ++attempt) {
        buf.resize(bufSize);
        ULONG needed = 0;
        NTSTATUS st = fn(5 /* SystemProcessInformation */, buf.data(), bufSize, &needed);
        if (st >= 0) {
            size_t offset = 0;
            while (offset + sizeof(FullSystemProcessInfo) <= buf.size()) {
                const auto* spi = reinterpret_cast<const FullSystemProcessInfo*>(buf.data() + offset);
                ProcessCommitEntry e;
                e.pid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(spi->UniqueProcessId));
                if (spi->ImageName.Buffer && spi->ImageName.Length > 0) {
                    e.name = wideToUtf8(spi->ImageName.Buffer, spi->ImageName.Length / sizeof(wchar_t));
                } else {
                    e.name = (e.pid == 0) ? "System Idle Process" : "System";
                }
                e.private_commit_bytes = static_cast<uint64_t>(spi->PrivatePageCount);
                e.working_set_bytes = static_cast<uint64_t>(spi->WorkingSetSize);
                e.handle_count = spi->HandleCount;
                e.thread_count = spi->NumberOfThreads;
                result.push_back(std::move(e));
                if (spi->NextEntryOffset == 0) break;
                offset += spi->NextEntryOffset;
            }
            break;
        }
        bufSize = (needed > bufSize) ? (needed + 64 * 1024) : (bufSize * 2);
        if (bufSize > 32 * 1024 * 1024) break;
    }

    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.private_commit_bytes > b.private_commit_bytes;
    });
    if (result.size() > topN) result.resize(topN);
    return result;
}

bool PerfSampler::writeProcessSnapshotFile(
    const std::wstring& perfDir,
    const PerfSample& sample,
    const std::vector<ProcessCommitEntry>& procs,
    std::wstring& outFilePath) {
    try {
        std::filesystem::create_directories(perfDir);
        auto now = std::chrono::system_clock::now();
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm localTm = {};
        localtime_s(&localTm, &tt);

        wchar_t fname[64] = {};
        wcsftime(fname, 64, L"snap-%Y%m%d-%H%M%S.txt", &localTm);
        auto path = std::filesystem::path(perfDir) / fname;
        outFilePath = path.wstring();

        std::ofstream f(path, std::ios::trunc);
        if (!f) return false;
        constexpr double MB = 1048576.0;
        f << std::fixed << std::setprecision(1);
        f << "OmniTool 内存取证快照\n";
        f << "Commit: " << (sample.commit_used_bytes / MB) << " / " << (sample.commit_limit_bytes / MB)
          << " MB (" << sample.commitPercent() << "%)\n";
        f << "Physical: " << ((sample.physical_total_bytes - sample.physical_avail_bytes) / MB)
          << " / " << (sample.physical_total_bytes / MB) << " MB (" << sample.physicalPercent() << "%)\n";
        f << "CPU: " << sample.cpu_percent << "%  Processes: " << sample.process_count
          << "  Handles: " << sample.handle_count << "\n\n";
        f << "PID\tCommit(MB)\tWorkingSet(MB)\tHandles\tThreads\tProcess\n";
        for (const auto& p : procs) {
            f << p.pid << "\t" << (p.private_commit_bytes / MB) << "\t"
              << (p.working_set_bytes / MB) << "\t" << p.handle_count << "\t"
              << p.thread_count << "\t" << p.name << "\n";
        }
        return f.good();
    } catch (...) {
        return false;
    }
}

bool PerfSampler::appendHistoryCsv(const std::wstring& perfDir, const PerfSample& sample) {
    try {
        std::filesystem::create_directories(perfDir);
        auto now = std::chrono::system_clock::now();
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm localTm = {};
        localtime_s(&localTm, &tt);

        wchar_t fname[64] = {};
        wcsftime(fname, 64, L"history-%Y-%m-%d.csv", &localTm);
        auto path = std::filesystem::path(perfDir) / fname;
        bool needHeader = !std::filesystem::exists(path);

        std::ofstream f(path, std::ios::app);
        if (!f) return false;
        if (needHeader) {
            f << "time,cpu_percent,commit_mb,commit_limit_mb,commit_percent,physical_percent,kernel_paged_mb,kernel_nonpaged_mb,process_count\n";
        }
        char tbuf[32] = {};
        strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &localTm);
        constexpr double MB = 1048576.0;
        f << std::fixed << std::setprecision(1)
          << tbuf << "," << sample.cpu_percent << ","
          << (sample.commit_used_bytes / MB) << "," << (sample.commit_limit_bytes / MB) << ","
          << sample.commitPercent() << "," << sample.physicalPercent() << ","
          << (sample.kernel_paged_bytes / MB) << "," << (sample.kernel_nonpaged_bytes / MB) << ","
          << sample.process_count << "\n";
        return f.good();
    } catch (...) {
        return false;
    }
}

void PerfSampler::pruneOldFiles(const std::wstring& perfDir, int keepDays) {
    if (keepDays < 1) keepDays = 1;
    try {
        if (!std::filesystem::exists(perfDir)) return;
        auto cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * keepDays);
        for (const auto& entry : std::filesystem::directory_iterator(perfDir)) {
            if (!entry.is_regular_file()) continue;
            auto name = entry.path().filename().wstring();
            if (name.rfind(L"history-", 0) == 0 || name.rfind(L"snap-", 0) == 0) {
                std::error_code ec;
                if (entry.last_write_time(ec) < cutoff && !ec) {
                    std::filesystem::remove(entry.path(), ec);
                }
            }
        }
    } catch (...) {
        // 清理失败不影响主流程
    }
}

} // namespace omnitool::perf
