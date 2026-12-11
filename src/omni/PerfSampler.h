#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace omnitool::perf {

/// 单次系统性能采样快照
struct PerfSample {
    int64_t timestamp_ms = 0;
    double cpu_percent = 0.0;
    uint64_t commit_used_bytes = 0;
    uint64_t commit_limit_bytes = 0;
    uint64_t physical_total_bytes = 0;
    uint64_t physical_avail_bytes = 0;
    uint64_t kernel_paged_bytes = 0;
    uint64_t kernel_nonpaged_bytes = 0;
    uint32_t process_count = 0;
    uint32_t handle_count = 0;

    double commitPercent() const {
        return commit_limit_bytes > 0
            ? (static_cast<double>(commit_used_bytes) * 100.0 / static_cast<double>(commit_limit_bytes))
            : 0.0;
    }
    double physicalPercent() const {
        return physical_total_bytes > 0
            ? (static_cast<double>(physical_total_bytes - physical_avail_bytes) * 100.0 /
               static_cast<double>(physical_total_bytes))
            : 0.0;
    }
};

/// 进程提交内存排行项（用于取证快照，零 ReadProcessMemory / 零 OpenProcess 敏感权限）
struct ProcessCommitEntry {
    uint32_t pid = 0;
    std::string name;
    uint64_t private_commit_bytes = 0;
    uint64_t working_set_bytes = 0;
    uint32_t handle_count = 0;
    uint32_t thread_count = 0;
};

/// 性能采样与内存耗尽取证引擎
class PerfSampler {
public:
    /// 采集一次实时指标（自动兼容 Win11 26300 的 104B K32GetPerformanceInfo 结构体布局）
    bool sampleOnce(PerfSample& out);

    /// 通过 NtQuerySystemInformation(SystemProcessInformation) 零权限抓取 Top N 内存占用进程
    static std::vector<ProcessCommitEntry> captureTopProcesses(size_t topN = 25);

    /// 将 Top 进程取证快照落盘到 perf/snap-YYYYMMDD-HHMMSS.txt
    static bool writeProcessSnapshotFile(
        const std::wstring& perfDir,
        const PerfSample& sample,
        const std::vector<ProcessCommitEntry>& procs,
        std::wstring& outFilePath);

    /// 追加采样记录到每日 CSV（perf/history-YYYY-MM-DD.csv）
    static bool appendHistoryCsv(const std::wstring& perfDir, const PerfSample& sample);

    /// 清理超过 keepDays 天的旧历史文件
    static void pruneOldFiles(const std::wstring& perfDir, int keepDays);

private:
    bool has_last_times_ = false;
    uint64_t last_idle_ = 0;
    uint64_t last_kernel_ = 0;
    uint64_t last_user_ = 0;
};

} // namespace omnitool::perf
