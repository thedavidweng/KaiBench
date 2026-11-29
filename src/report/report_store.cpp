#include "report/report_store.hpp"
#include "report/json_v1.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string_view>
#if !defined(KAIBENCH_TARGET_NS2)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace kaibench::report {

namespace {

std::string encode_report_id(const std::string& id) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : id) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out += '%';
            out += hex[c >> 4U];
            out += hex[c & 0xFU];
        }
    }
    return out;
}

bool parse_uint_digits(std::string_view s, int& out) noexcept {
    if (s.empty()) {
        return false;
    }
    int v = 0;
    for (unsigned char c : s) {
        if (c < '0' || c > '9') {
            return false;
        }
        v = v * 10 + static_cast<int>(c - '0');
    }
    out = v;
    return true;
}

std::uint64_t utc_calendar_to_epoch(int year, int month, int day, int hour, int min, int sec) noexcept {
    if (year < 1970 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 60) {
        return 0ULL;
    }
    // Howard Hinnant's civil-from-days / days-from-civil algorithm (portable across newlib & POSIX).
    std::int64_t y = static_cast<std::int64_t>(year) - (month <= 2 ? 1 : 0);
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const std::int64_t yoe = y - era * 400;
    const std::int64_t m = static_cast<std::int64_t>(month);
    const std::int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + static_cast<std::int64_t>(day) - 1;
    const std::int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const std::int64_t days = era * 146097 + doe - 719468;
    const std::int64_t total_sec =
        days * 86400LL + static_cast<std::int64_t>(hour) * 3600LL +
        static_cast<std::int64_t>(min) * 60LL + static_cast<std::int64_t>(sec);
    return (total_sec > 0) ? static_cast<std::uint64_t>(total_sec) : 0ULL;
}

bool parse_iso_utc(std::string_view iso, std::uint64_t& epoch_out, std::string& display_out) {
    // Expected: YYYY-MM-DDTHH:MM:SSZ
    if (iso.size() < 19U || iso[4] != '-' || iso[7] != '-' ||
        (iso[10] != 'T' && iso[10] != ' ') || iso[13] != ':' || iso[16] != ':') {
        return false;
    }
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    if (!parse_uint_digits(iso.substr(0, 4), y) ||
        !parse_uint_digits(iso.substr(5, 2), mo) ||
        !parse_uint_digits(iso.substr(8, 2), d) ||
        !parse_uint_digits(iso.substr(11, 2), h) ||
        !parse_uint_digits(iso.substr(14, 2), mi) ||
        !parse_uint_digits(iso.substr(17, 2), s)) {
        return false;
    }
    epoch_out = utc_calendar_to_epoch(y, mo, d, h, mi, s);
    char buf[80];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02dZ", y, mo, d, h, mi, s);
    display_out = buf;
    return true;
}

bool parse_run_id_timestamp(std::string_view run_id, std::uint64_t& epoch_out, std::string& display_out) {
    // Expected: kb-YYYYMMDD-HHMMSS-...
    if (run_id.size() < 18U || run_id.substr(0, 3) != "kb-" || run_id[11] != '-') {
        return false;
    }
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    if (!parse_uint_digits(run_id.substr(3, 4), y) ||
        !parse_uint_digits(run_id.substr(7, 2), mo) ||
        !parse_uint_digits(run_id.substr(9, 2), d) ||
        !parse_uint_digits(run_id.substr(12, 2), h) ||
        !parse_uint_digits(run_id.substr(14, 2), mi) ||
        !parse_uint_digits(run_id.substr(16, 2), s)) {
        return false;
    }
    epoch_out = utc_calendar_to_epoch(y, mo, d, h, mi, s);
    char buf[80];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02dZ", y, mo, d, h, mi, s);
    display_out = buf;
    return true;
}

std::string format_epoch_utc(std::uint64_t epoch_s) {
    if (epoch_s == 0ULL) {
        return "Unknown time";
    }
    const std::time_t t = static_cast<std::time_t>(epoch_s);
    std::tm tm_utc{};
    if (epoch_s > static_cast<std::uint64_t>(std::numeric_limits<std::time_t>::max()) ||
        gmtime_r(&t, &tm_utc) == nullptr) {
        return "Unknown time";
    }
    char buf[80];
    std::snprintf(buf,
                  sizeof(buf),
                  "%04d-%02d-%02d %02d:%02d:%02dZ",
                  tm_utc.tm_year + 1900,
                  tm_utc.tm_mon + 1,
                  tm_utc.tm_mday,
                  tm_utc.tm_hour,
                  tm_utc.tm_min,
                  tm_utc.tm_sec);
    return std::string(buf);
}

void populate_sort_metadata(SavedReportEntry& entry) {
    std::uint64_t parsed_epoch = 0ULL;
    std::string display;
    if (!entry.report.created_at_utc.empty() &&
        parse_iso_utc(entry.report.created_at_utc, parsed_epoch, display)) {
        entry.sort_epoch_s =
            (entry.report.created_at_epoch_s > 0ULL) ? entry.report.created_at_epoch_s : parsed_epoch;
        entry.display_datetime = std::move(display);
        return;
    }
    if (entry.report.created_at_epoch_s > 0ULL) {
        entry.sort_epoch_s = entry.report.created_at_epoch_s;
        entry.display_datetime = format_epoch_utc(entry.report.created_at_epoch_s);
        return;
    }
    if (parse_run_id_timestamp(entry.report.run_id, parsed_epoch, display)) {
        entry.sort_epoch_s = parsed_epoch;
        entry.display_datetime = std::move(display);
        return;
    }
    entry.sort_epoch_s = 0ULL;
    entry.display_datetime = "Unknown time";
}

bool is_valid_kaibench_report(const bench::BenchmarkReport& rep) noexcept {
    return rep.schema_version == "1.0" && !rep.run_id.empty();
}

}  // namespace

std::string default_report_directory() {
#if defined(KAIBENCH_TARGET_NS2)
    return "sdmc:/config/KaiBench";
#else
    return "./kaibench-reports";
#endif
}

WriteReportResult write_report_atomic(const std::string& directory,
                                        const bench::BenchmarkReport& report) {
    WriteReportResult result{};
    if (directory.empty()) {
        result.error = bench::StructuredError{
            "storage", "INVALID_DIRECTORY", "Report directory path is empty", "write_report_atomic"};
        return result;
    }

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        result.error = bench::StructuredError{
            "storage",
            std::to_string(ec.value()),
            "Failed to create report directory: " + ec.message(),
            directory};
        return result;
    }

    if (report.run_id.empty()) {
        result.error = {"storage", "INVALID_RUN_ID", "Report ID is empty", directory};
        return result;
    }
    const std::string stem = encode_report_id(report.run_id);
    std::string dir_norm = directory;
    while (dir_norm.size() > 1 && dir_norm.back() == '/') {
        dir_norm.pop_back();
    }
    const std::string final_path = dir_norm + "/" + stem + ".json";
    const std::string tmp_path = final_path + ".tmp";

    const std::string payload = serialize_report_json_v1(report);
#if !defined(KAIBENCH_TARGET_NS2)
    const int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        result.error = bench::StructuredError{
            "storage",
            std::to_string(errno),
            std::string("Failed to open temp report file: ") + std::strerror(errno),
            tmp_path};
        return result;
    }

    std::size_t total_written = 0U;
    int write_errno = 0;
    while (total_written < payload.size()) {
        const ssize_t n =
            ::write(fd, payload.data() + total_written, payload.size() - total_written);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            write_errno = n == 0 ? EIO : errno;
            break;
        }
        total_written += static_cast<std::size_t>(n);
    }
    if (write_errno == 0 && ::fsync(fd) != 0) write_errno = errno;
    if (::close(fd) != 0 && write_errno == 0) write_errno = errno;

    if (write_errno != 0) {
        std::remove(tmp_path.c_str());
        result.error = bench::StructuredError{
            "storage",
            std::to_string(write_errno),
            "Incomplete write to temp report file",
            tmp_path};
        return result;
    }
#else
    std::FILE* fp = std::fopen(tmp_path.c_str(), "wbx");
    if (fp == nullptr) {
        result.error = bench::StructuredError{
            "storage",
            std::to_string(errno),
            std::string("Failed to open temp report file: ") + std::strerror(errno),
            tmp_path};
        return result;
    }

    const std::size_t written = std::fwrite(payload.data(), 1U, payload.size(), fp);
    int write_errno = written == payload.size() ? 0 : (errno ? errno : EIO);
    if (std::fflush(fp) != 0 && write_errno == 0) write_errno = errno;
    if (std::fclose(fp) != 0 && write_errno == 0) write_errno = errno;
    if (write_errno != 0) {
        std::remove(tmp_path.c_str());
        result.error = bench::StructuredError{
            "storage",
            std::to_string(write_errno),
            "Incomplete write to temp report file",
            tmp_path};
        return result;
    }
#endif

#if defined(__APPLE__)
    const int rename_result = ::renamex_np(tmp_path.c_str(), final_path.c_str(), RENAME_EXCL);
#elif defined(__linux__)
    const int rename_result = ::renameat2(AT_FDCWD, tmp_path.c_str(), AT_FDCWD, final_path.c_str(), RENAME_NOREPLACE);
#else
    // The Switch filesystem rename operation rejects an existing destination.
    const int rename_result = std::rename(tmp_path.c_str(), final_path.c_str());
#endif
    if (rename_result != 0) {
        const int rename_errno = errno;
        std::remove(tmp_path.c_str());
        result.error = bench::StructuredError{
            "storage",
            std::to_string(rename_errno),
            std::string("Atomic rename failed: ") + std::strerror(rename_errno),
            final_path};
        return result;
    }

    result.ok = true;
    result.final_path = final_path;
    return result;
}

bool write_diagnostic_file_overwrite(const std::string& path, std::string_view content) {
    if (path.empty()) {
        return false;
    }

    const std::filesystem::path target_path(path);
    const std::filesystem::path parent = target_path.parent_path();
    std::error_code ec;
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return false;
        }
    }

    const std::string tmp_path = path + ".tmp";
    std::FILE* fp = std::fopen(tmp_path.c_str(), "wb");
    if (fp == nullptr) {
        return false;
    }

    const bool written =
        content.empty() || std::fwrite(content.data(), 1U, content.size(), fp) == content.size();
    const bool flushed = std::fflush(fp) == 0;
#if !defined(KAIBENCH_TARGET_NS2)
    const bool synced = ::fsync(fileno(fp)) == 0;
#else
    constexpr bool synced = true;
#endif
    const bool closed = std::fclose(fp) == 0;
    if (!written || !flushed || !synced || !closed) {
        std::remove(tmp_path.c_str());
        return false;
    }

    errno = 0;
    if (std::remove(path.c_str()) != 0 && errno != ENOENT) {
        std::error_code exists_ec;
        if (std::filesystem::exists(target_path, exists_ec) || exists_ec) {
            std::remove(tmp_path.c_str());
            return false;
        }
    }

    if (std::rename(tmp_path.c_str(), path.c_str()) != 0) {
        std::remove(tmp_path.c_str());
        return false;
    }

    return true;
}

bool read_report_file(const std::string& path,
                      bench::BenchmarkReport& out,
                      std::string& error_out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        error_out = "Failed to open report file: " + path;
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return deserialize_report_json_v1(oss.str(), out, error_out);
}

HistoryLoadResult list_saved_reports(const std::string& directory) {
    HistoryLoadResult out{};
    if (directory.empty()) {
        return out;
    }

    std::error_code ec;
    if (!std::filesystem::exists(directory, ec)) {
        if (ec) {
            out.errors.push_back(bench::StructuredError{
                "storage", std::to_string(ec.value()), ec.message(), directory});
        }
        return out;
    }
    if (!std::filesystem::is_directory(directory, ec)) {
        out.errors.push_back(bench::StructuredError{
            "storage", "NOT_A_DIRECTORY", "Report path is not a directory", directory});
        return out;
    }

    const std::filesystem::directory_iterator end;
    for (std::filesystem::directory_iterator it(directory, ec); !ec && it != end; it.increment(ec)) {
        const auto& dir_ent = *it;
        std::error_code file_ec;
        if (!dir_ent.is_regular_file(file_ec)) {
            continue;
        }
        const std::filesystem::path p = dir_ent.path();
        if (p.extension() != ".json") {
            continue;
        }

        bench::BenchmarkReport rep{};
        std::string parse_err;
        if (!read_report_file(p.string(), rep, parse_err) || !is_valid_kaibench_report(rep)) {
            out.skipped_files.push_back(p.filename().string());
            continue;
        }

        SavedReportEntry entry{};
        entry.file_path = p.string();
        entry.file_name = p.filename().string();
        entry.report = std::move(rep);
        populate_sort_metadata(entry);
        out.entries.push_back(std::move(entry));
    }

    if (ec) {
        out.errors.push_back(bench::StructuredError{"storage", std::to_string(ec.value()), ec.message(), directory});
    }

    std::sort(out.entries.begin(), out.entries.end(), [](const SavedReportEntry& a, const SavedReportEntry& b) {
        if (a.sort_epoch_s != b.sort_epoch_s) {
            return a.sort_epoch_s > b.sort_epoch_s;
        }
        if (a.display_datetime != b.display_datetime) {
            return a.display_datetime > b.display_datetime;
        }
        if (a.report.run_id != b.report.run_id) {
            return a.report.run_id > b.report.run_id;
        }
        return a.file_name < b.file_name;
    });

    return out;
}

ClearHistoryResult clear_app_owned_reports(const std::string& directory) {
    ClearHistoryResult out{};
    if (directory.empty()) {
        out.errors.push_back(bench::StructuredError{
            "storage", "INVALID_DIRECTORY", "Report directory path is empty", "clear_app_owned_reports"});
        return out;
    }

    std::error_code ec;
    if (!std::filesystem::exists(directory, ec)) {
        if (ec) {
            out.errors.push_back(bench::StructuredError{
                "storage", std::to_string(ec.value()), ec.message(), directory});
            return out;
        }
        out.ok = true;
        return out;
    }
    if (!std::filesystem::is_directory(directory, ec)) {
        out.errors.push_back(bench::StructuredError{
            "storage", "NOT_A_DIRECTORY", "Report path is not a directory", directory});
        return out;
    }

    std::vector<std::filesystem::path> targets;
    for (const auto& dir_ent : std::filesystem::directory_iterator(directory, ec)) {
        if (ec) {
            out.errors.push_back(bench::StructuredError{
                "storage", std::to_string(ec.value()), ec.message(), directory});
            return out;
        }
        std::error_code file_ec;
        if (!dir_ent.is_regular_file(file_ec)) {
            ++out.preserved_count;
            continue;
        }
        const std::filesystem::path p = dir_ent.path();
        if (p.extension() != ".json") {
            ++out.preserved_count;
            continue;
        }

        bench::BenchmarkReport rep{};
        std::string parse_err;
        if (!read_report_file(p.string(), rep, parse_err) || !is_valid_kaibench_report(rep)) {
            ++out.preserved_count;
            continue;
        }
        targets.push_back(p);
    }

    for (const auto& p : targets) {
        std::error_code rm_ec;
        if (std::filesystem::remove(p, rm_ec) && !rm_ec) {
            ++out.removed_count;
        } else {
            out.errors.push_back(bench::StructuredError{
                "storage",
                rm_ec ? std::to_string(rm_ec.value()) : "REMOVE_FAILED",
                rm_ec ? rm_ec.message() : "Failed to remove KaiBench report",
                p.string()});
        }
    }

    out.ok = out.errors.empty();
    return out;
}

}  // namespace kaibench::report
