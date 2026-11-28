#include "report/report_store.hpp"
#include "report/json_v1.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#if !defined(KAIBENCH_TARGET_NS2)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace kaibench::report {

namespace {

std::string sanitize_filename_component(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) {
        return "kaibench_run";
    }
    return out;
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

    const std::string stem = sanitize_filename_component(report.run_id);
    std::string dir_norm = directory;
    while (dir_norm.size() > 1 && dir_norm.back() == '/') {
        dir_norm.pop_back();
    }
    const std::string final_path = dir_norm + "/" + stem + ".json";
    const std::string tmp_path = final_path + ".tmp";

    const std::string payload = serialize_report_json_v1(report);
#if !defined(KAIBENCH_TARGET_NS2)
    const int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        result.error = bench::StructuredError{
            "storage",
            std::to_string(errno),
            std::string("Failed to open temp report file: ") + std::strerror(errno),
            tmp_path};
        return result;
    }

    std::size_t total_written = 0U;
    bool write_ok = true;
    while (total_written < payload.size()) {
        const ssize_t n =
            ::write(fd, payload.data() + total_written, payload.size() - total_written);
        if (n <= 0) {
            write_ok = false;
            break;
        }
        total_written += static_cast<std::size_t>(n);
    }
    const bool sync_ok = write_ok && (::fsync(fd) == 0);
    const bool close_ok = (::close(fd) == 0);

    if (!write_ok || !sync_ok || !close_ok) {
        std::remove(tmp_path.c_str());
        result.error = bench::StructuredError{
            "storage",
            std::to_string(errno),
            "Incomplete write to temp report file",
            tmp_path};
        return result;
    }
#else
    std::FILE* fp = std::fopen(tmp_path.c_str(), "wb");
    if (fp == nullptr) {
        result.error = bench::StructuredError{
            "storage",
            std::to_string(errno),
            std::string("Failed to open temp report file: ") + std::strerror(errno),
            tmp_path};
        return result;
    }

    const std::size_t written = std::fwrite(payload.data(), 1U, payload.size(), fp);
    const bool flush_ok = (std::fflush(fp) == 0);
    const bool close_ok = (std::fclose(fp) == 0);

    if (written != payload.size() || !flush_ok || !close_ok) {
        std::remove(tmp_path.c_str());
        result.error = bench::StructuredError{
            "storage",
            std::to_string(errno),
            "Incomplete write to temp report file",
            tmp_path};
        return result;
    }
#endif

    if (std::rename(tmp_path.c_str(), final_path.c_str()) != 0) {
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

}  // namespace kaibench::report
