#include "test_runner.hpp"

#include "report/comparison.hpp"
#include "report/report_store.hpp"

#include <algorithm>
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
    bool allow_additional_items{false};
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
            if (spec == "*") {
                item.allow_additional_items = true;
                continue;
            }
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

void check_host_observations(const std::filesystem::path& path, const ParityCase& test,
                             const ReportComparison& comparison) {
    std::ifstream in(path);
    KB_EXPECT_TRUE(in.good());
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream row(line);
        std::vector<std::string> fields;
        for (std::string field; std::getline(row, field, '\t');) fields.push_back(field);
        KB_EXPECT_TRUE(fields.size() == 8U || fields.size() == 9U);
        if (fields[0] != test.id) continue;
        const auto it = std::find_if(comparison.items.begin(), comparison.items.end(),
                                     [&](const auto& item) { return item.test_id == "host_profile." + fields[1]; });
        if (it == comparison.items.end()) throw std::runtime_error(test.id + ": missing " + fields[1]);
        const std::string context = test.id + ": " + fields[1];
        const std::string differs = !it->observation_differs ? "-" : (*it->observation_differs ? "true" : "false");
        const auto note = it->mismatch_reasons.empty() ? it->observation_note : it->mismatch_reasons.front();
        if (comparison_status_id(it->status) != fields[2] || it->observed_a != fields[3] ||
            it->observed_b != fields[4] || it->observation_status_a != fields[5] ||
            it->observation_status_b != fields[6] || differs != fields[7] ||
            note != (fields.size() == 9U ? fields[8] : "")) {
            throw std::runtime_error(context + " observation mismatch: " + it->summary_line);
        }
        KB_EXPECT_EQ(it->direction, MetricDirection::Neutral);
        KB_EXPECT_FALSE(it->b_normalized_ratio.has_value());
        KB_EXPECT_FALSE(it->normalized_gain_percent.has_value());
    }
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
        if (!item.allow_additional_items && cmp.items.size() != item.items.size()) {
            throw std::runtime_error(item.id + " item count mismatch");
        }
        for (const auto& [id, expected] : item.items) {
            const auto found = std::find_if(cmp.items.begin(), cmp.items.end(),
                                            [&](const auto& result) { return result.test_id == id; });
            if (found == cmp.items.end()) {
                throw std::runtime_error(item.id + " missing test " + id);
            }
            if (comparison_status_id(found->status) != expected) {
                throw std::runtime_error(item.id + " " + id + " status " +
                                         comparison_status_id(found->status) + " != " + expected);
            }
        }
        check_host_observations(dir / "host-observations.tsv", item, cmp);
    }
#endif
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
