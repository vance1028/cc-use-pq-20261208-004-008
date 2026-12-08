#pragma once
#include "delivery/ledger.hpp"
#include "network/model.hpp"

#include <istream>
#include <map>
#include <string>
#include <vector>

namespace handoff {

enum class ReviewDisposition { still_valid, needs_correction, inconclusive };
const char* review_disposition_name(ReviewDisposition value);
Decision parse_decision(const std::string& name);

// A late supply assay submitted after the handoff voucher was issued. The
// instrument reading is only known to have become effective somewhere inside
// [earliest_effective, latest_effective]; received_at is when the laboratory
// delivered the report and never changes which material the reading describes.
struct Amendment {
    std::string id;
    std::string source;
    std::size_t port{};
    double assay{};
    Time earliest_effective{};
    Time latest_effective{};
    Time received_at{};
};

struct AmendmentSet {
    std::vector<Amendment> reports;
    std::map<std::string, std::size_t> by_id;
};

AmendmentSet read_amendments(std::istream& input);
AmendmentSet load_amendments(const std::filesystem::path& path);
// Canonical fingerprint of one report's substantive content.
std::string amendment_fingerprint(const Plan& plan, const Amendment& amendment);

// A voucher row taken from a previously published receipts bundle.
struct Voucher {
    std::string receipt;
    double volume{};
    double mass{};
    bool has_assay{};
    double assay{};
    Decision decision{};
};

struct VoucherSet {
    std::vector<Voucher> rows;
    std::map<std::string, std::size_t> by_receipt;
};

VoucherSet read_vouchers(std::istream& input);
VoucherSet load_vouchers(const std::filesystem::path& path);

}
