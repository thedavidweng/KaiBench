#include "test_runner.hpp"

#include "report/comparison.hpp"
#include "report/report_store.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace kaibench::bench;
using namespace kaibench::report;

const char* experiment_class_id(ComparisonExperimentClass c) noexcept {
    switch (c) {
        case ComparisonExperimentClass::Controlled:
            return "controlled";
        case ComparisonExperimentClass::IntentionalCrossContext:
            return "intentional_cross_context";
        case ComparisonExperimentClass::CrossContextWithUncontrolledDiffs:
            return "cross_context_with_uncontrolled_diffs";
        case ComparisonExperimentClass::UncontrolledDifferences:
            return "uncontrolled_differences";
    }
    return "controlled";
}

const char* comparison_status_id(ComparisonStatus s) noexcept {
    switch (s) {
        case ComparisonStatus::Comparable:
            return "comparable";
        case ComparisonStatus::Incomparable:
            return "incomparable";
        case ComparisonStatus::MissingInA:
            return "missing_in_baseline";
        case ComparisonStatus::MissingInB:
            return "missing_in_candidate";
    }
    return "incomparable";
}

struct ParityCase {
    std::string id;
    std::string base_file;
    std::string candidate_file;
    std::string experiment_class;
    bool partial{false};
    bool host_differs{false};
    bool host_intentional{false};
    std::unordered_map<std::string, std::string> items;
};

std::vector<ParityCase> load_cases(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error("missing parity cases: " + path.string());
    }
    std::vector<ParityCase> cases;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        std::istringstream row(line);
        ParityCase item;
        int partial = 0;
        int differs = 0;
        int intentional = 0;
        std::string item_spec;
        row >> item.id >> item.base_file >> item.candidate_file >> item.experiment_class >> partial >>
            differs >> intentional >> item_spec;
        if (!row || item.id.empty()) {
            throw std::runtime_error("malformed parity case line: " + line);
        }
        item.partial = partial != 0;
        item.host_differs = differs != 0;
        item.host_intentional = intentional != 0;
        std::stringstream specs(item_spec);
        std::string spec;
        while (std::getline(specs, spec, ',')) {
            const auto eq = spec.find('=');
            if (eq == std::string::npos) {
                throw std::runtime_error("malformed parity item spec: " + spec);
            }
            item.items.emplace(spec.substr(0, eq), spec.substr(eq + 1));
        }
        cases.push_back(std::move(item));
    }
    return cases;
}

KB_TEST(shared_parity_vectors_match_cpp_comparison) {
#ifndef KAIBENCH_SOURCE_DIR
    throw std::runtime_error("KAIBENCH_SOURCE_DIR is not set");
#else
    const std::filesystem::path dir =
        std::filesystem::path(KAIBENCH_SOURCE_DIR) / "docs" / "verification" / "fixtures" / "parity";
    const auto cases = load_cases(dir / "cases.txt");
    KB_EXPECT_TRUE(cases.size() >= 8U);
    for (const auto& item : cases) {
        BenchmarkReport base{};
        BenchmarkReport cand{};
        std::string err;
        KB_EXPECT_TRUE(read_report_file((dir / item.base_file).string(), base, err));
        KB_EXPECT_TRUE(read_report_file((dir / item.candidate_file).string(), cand, err));
        const ReportComparison cmp = compare_reports(base, cand);
        if (experiment_class_id(cmp.context.experiment_class) != item.experiment_class) {
            throw std::runtime_error(item.id + " experiment class " +
                                     experiment_class_id(cmp.context.experiment_class) + " != " +
                                     item.experiment_class);
        }
        KB_EXPECT_EQ(cmp.context.has_partial_or_cancelled_run, item.partial);
        const EnvironmentDiffItem* host = nullptr;
        for (const auto& env : cmp.context.env_items) {
            if (env.label == "Host Program ID") {
                host = &env;
                break;
            }
        }
        if (host == nullptr) {
            throw std::runtime_error(item.id + " missing Host Program ID row");
        }
        KB_EXPECT_EQ(host->differs, item.host_differs);
        KB_EXPECT_EQ(host->intentional_axis, item.host_intentional);
        if (cmp.items.size() != item.items.size()) {
            throw std::runtime_error(item.id + " item count mismatch");
        }
        for (const auto& got : cmp.items) {
            const auto it = item.items.find(got.test_id);
            if (it == item.items.end()) {
                throw std::runtime_error(item.id + " unexpected test " + got.test_id);
            }
            if (comparison_status_id(got.status) != it->second) {
                throw std::runtime_error(item.id + " " + got.test_id + " status " +
                                         comparison_status_id(got.status) + " != " + it->second);
            }
        }
    }
#endif
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
