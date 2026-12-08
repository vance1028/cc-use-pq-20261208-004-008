#include "review/amendment.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <locale>
#include <sstream>
#include <stdexcept>

#include "review/digest.hpp"

namespace handoff {
namespace {

class Line {
public:
    explicit Line(std::string text) : stream_(std::move(text)) {
        stream_.imbue(std::locale::classic());
    }

    std::string word(const char* label) {
        std::string value;
        if (!(stream_ >> value)) {
            throw std::runtime_error(std::string("missing ") + label);
        }
        return value;
    }

    template<typename T = Time>
    T integer(const char* label) {
        const auto value = word(label);
        T result{};
        const auto first = value.data();
        const auto last = first + value.size();
        const auto parsed = std::from_chars(first, last, result);
        if (parsed.ec != std::errc{} || parsed.ptr != last) {
            throw std::runtime_error(std::string("invalid integer for ") + label + ": " + value);
        }
        return result;
    }

    double number(const char* label) {
        const auto value = word(label);
        std::istringstream parser(value);
        parser.imbue(std::locale::classic());
        double result{};
        if (!(parser >> result) || !parser.eof() || !std::isfinite(result)) {
            throw std::runtime_error(std::string("invalid number for ") + label + ": " + value);
        }
        return result;
    }

    bool done() { return (stream_ >> std::ws).eof(); }

private:
    std::istringstream stream_;
};

bool valid_identifier(const std::string& name) {
    if (name.empty() || name.size() > 48) {
        return false;
    }
    return name.find_first_not_of(
               "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-") ==
           std::string::npos;
}

std::vector<std::string> split_csv(const std::string& row) {
    std::vector<std::string> fields;
    std::string field;
    for (const char ch : row) {
        if (ch == ',') {
            fields.push_back(field);
            field.clear();
        } else if (ch != '\r') {
            field.push_back(ch);
        }
    }
    fields.push_back(field);
    return fields;
}

}

const char* review_disposition_name(ReviewDisposition value) {
    switch (value) {
    case ReviewDisposition::still_valid: return "still_valid";
    case ReviewDisposition::needs_correction: return "needs_correction";
    case ReviewDisposition::inconclusive: return "inconclusive";
    }
    throw std::logic_error("unknown review disposition");
}

Decision parse_decision(const std::string& name) {
    for (auto decision : {Decision::no_volume, Decision::insufficient, Decision::exceeds,
                          Decision::accepted}) {
        if (decision_name(decision) == name) {
            return decision;
        }
    }
    throw std::runtime_error("unknown voucher decision: " + name);
}

AmendmentSet read_amendments(std::istream& input) {
    constexpr std::size_t max_bytes = 16 * 1024 * 1024;
    constexpr std::size_t max_row = 1024;
    AmendmentSet set;
    std::array<char, max_row + 2> bytes{};
    std::size_t cursor = 0;
    bool header_seen = false;
    for (std::size_t line_number = 1; input.getline(bytes.data(), bytes.size()); ++line_number) {
        const auto count = static_cast<std::size_t>(input.gcount());
        const auto length = input.eof() ? count : count - 1;
        cursor += count;
        std::string row(bytes.data(), length);
        if (cursor > max_bytes || length > max_row || row.find('\0') != std::string::npos) {
            throw std::runtime_error("amendment input exceeds record limits or contains NUL");
        }
        if (const auto comment = row.find('#'); comment != std::string::npos) {
            row.resize(comment);
        }
        try {
            Line line(std::move(row));
            if (line.done()) {
                continue;
            }
            const auto kind = line.word("record type");
            if (kind == "amendment-plan") {
                if (header_seen || line.integer("version") != 1 || !line.done()) {
                    throw std::runtime_error("expected single amendment-plan version 1 header");
                }
                header_seen = true;
                continue;
            }
            if (kind != "amendment") {
                throw std::runtime_error("unexpected declaration: " + kind);
            }
            Amendment report;
            report.id = line.word("amendment id");
            report.source = line.word("supply terminal");
            report.assay = line.number("assay");
            report.earliest_effective = line.integer("earliest effective time");
            report.latest_effective = line.integer("latest effective time");
            report.received_at = line.integer("received time");
            if (!line.done()) {
                throw std::runtime_error("unexpected extra field");
            }
            if (!valid_identifier(report.id)) {
                throw std::runtime_error("invalid amendment identifier: " + report.id);
            }
            if (!set.by_id.emplace(report.id, set.reports.size()).second) {
                throw std::runtime_error("duplicate amendment identifier: " + report.id);
            }
            set.reports.push_back(std::move(report));
        } catch (const std::runtime_error& error) {
            throw std::runtime_error("line " + std::to_string(line_number) + ": " + error.what());
        }
    }
    if (input.bad() || !input.eof()) {
        throw std::runtime_error("cannot read complete amendment file: record limits or I/O error");
    }
    if (!header_seen) {
        throw std::runtime_error("missing amendment-plan header");
    }
    if (set.reports.empty()) {
        throw std::runtime_error("amendment file contains no reports");
    }
    return set;
}

AmendmentSet load_amendments(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot open amendment file: " + path.string());
    }
    return read_amendments(in);
}

std::string amendment_fingerprint(const Plan& plan, const Amendment& amendment) {
    std::ostringstream canonical;
    canonical.imbue(std::locale::classic());
    canonical.precision(17);
    canonical << "id=" << amendment.id << "|port=" << plan.ports.at(amendment.port).name
              << "|assay=" << amendment.assay
              << "|earliest=" << amendment.earliest_effective
              << "|latest=" << amendment.latest_effective
              << "|received=" << amendment.received_at;
    return sha256_text(canonical.str());
}

VoucherSet read_vouchers(std::istream& input) {
    VoucherSet set;
    std::string row;
    if (!std::getline(input, row)) {
        throw std::runtime_error("voucher file is empty");
    }
    const auto header = split_csv(row);
    const std::vector<std::string> expected = {"receipt", "outlet", "start_us", "end_us",
        "volume_L", "tracer_mg", "assay_mg_per_L", "minimum_L", "maximum_mg_per_L", "decision"};
    if (header != expected) {
        throw std::runtime_error("voucher header does not match receipts.csv contract");
    }
    for (std::size_t line_number = 2; std::getline(input, row); ++line_number) {
        if (!row.empty() && row.back() == '\r') {
            row.pop_back();
        }
        if (row.empty()) {
            continue;
        }
        const auto fields = split_csv(row);
        if (fields.size() != expected.size()) {
            throw std::runtime_error("line " + std::to_string(line_number) +
                                     ": voucher row has wrong column count");
        }
        Voucher voucher;
        voucher.receipt = fields[0];
        try {
            voucher.volume = std::stod(fields[4]);
            voucher.mass = std::stod(fields[5]);
            voucher.has_assay = !fields[6].empty();
            if (voucher.has_assay) {
                voucher.assay = std::stod(fields[6]);
            }
            voucher.decision = parse_decision(fields[9]);
        } catch (const std::exception& error) {
            throw std::runtime_error("line " + std::to_string(line_number) +
                                     ": invalid voucher row: " + error.what());
        }
        if (!set.by_receipt.emplace(voucher.receipt, set.rows.size()).second) {
            throw std::runtime_error("duplicate voucher receipt: " + voucher.receipt);
        }
        set.rows.push_back(std::move(voucher));
    }
    if (set.rows.empty()) {
        throw std::runtime_error("voucher file contains no receipts");
    }
    return set;
}

VoucherSet load_vouchers(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot open voucher file: " + path.string());
    }
    return read_vouchers(in);
}

}
