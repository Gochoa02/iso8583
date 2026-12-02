#include "iso8583_parser.hpp"

#include <utility>

namespace payment_gateway {

Iso8583Parser::Iso8583Parser(FieldTable fields)
    : fields_(std::move(fields)) {}

Iso8583Parser::FieldTable Iso8583Parser::nibss_fields() {
    FieldTable table{};

    table[2]   = {FieldFormat::llvar,  19};  // Primary Account Number (PAN) - n..19
    table[3]   = {FieldFormat::fixed,   6};  // Processing Code - n 6
    table[4]   = {FieldFormat::fixed,  12};  // Amount, Transaction - n 12
    table[7]   = {FieldFormat::fixed,  10};  // Transmission Date & Time (MMDDhhmmss) - n 10

    table[11]  = {FieldFormat::fixed,   6};  // Systems Trace Audit Number (STAN) - n 6
    table[12]  = {FieldFormat::fixed,   6};  // Time, Local Transaction (hhmmss) - n 6
    table[13]  = {FieldFormat::fixed,   4};  // Date, Local Transaction (MMDD) - n 4
    table[14]  = {FieldFormat::fixed,   4};  // Date, Expiration (YYMM) - n 4
    table[18]  = {FieldFormat::fixed,   4};  // Merchant Category Code (MCC) - n 4

    table[22]  = {FieldFormat::fixed,   3};  // Point of Service Entry Mode - n 3
    table[25]  = {FieldFormat::fixed,   2};  // Point of Service Condition Code - n 2

    table[32]  = {FieldFormat::llvar,  11};  // Acquiring Institution ID Code - n..11
    table[35]  = {FieldFormat::llvar,  37};  // Track 2 Data - z..37
    table[37]  = {FieldFormat::fixed,  12};  // Retrieval Reference Number (RRN) - an 12
    table[39]  = {FieldFormat::fixed,   2};  // Response Code - an 2

    table[41]  = {FieldFormat::fixed,   8};  // Card Acceptor Terminal ID - ans 8
    table[42]  = {FieldFormat::fixed,  15};  // Card Acceptor ID Code - ans 15
    table[49]  = {FieldFormat::fixed,   3};  // Currency Code, Transaction - n 3

    table[55]  = {FieldFormat::lllvar, 510}; // ICC System Related Data (EMV) - ans...255
    table[123] = {FieldFormat::lllvar,  15}; // POS Data Code - an...15

    return table;
}

std::string Iso8583Parser::parse_fixed(const std::string& wire,
                                       std::size_t& offset,
                                       std::size_t length) {
    // Check the remaining bytes, extract and advance the offset.

        if (offset > wire.size() || length > wire.size() - offset)
        throw ParseError("truncated field");

        auto value = wire.substr(offset, length);

        offset += length;
    
    (void)wire;
    (void)offset;
    (void)length;
    //throw ParseError("TODO: parse_fixed");
    return value;
}

std::string Iso8583Parser::parse_llvar(const std::string& wire,
                                       std::size_t& offset,
                                       std::size_t maximum) {
    // Read and validate a TWO-digit decimal length prefix.
    // Reject non-digits, oversized lengths and truncated values.

    if (offset > wire.size() || wire.size() - offset < 2) //Check truncated
        throw ParseError("truncated field");

    char d1 = wire[offset];
    char d2 = wire[offset + 1];

    if (!std::isdigit(d1) || !std::isdigit(d2)) {
        throw ParseError("non-digit in LLVAR length"); //Check non digits
    }

    auto vLen = wire.substr(offset,2);

    if( std::stoul(vLen) > maximum ){
        throw ParseError("Length exceeds maximum"); //Check oversize
    }

    auto value = wire.substr(offset+2,std::stoul(vLen));

    offset += (2 + std::stoul(vLen));

    (void)wire;
    (void)offset;
    (void)maximum;
    //throw ParseError("TODO: parse_llvar");
    return value;
}

std::string Iso8583Parser::parse_lllvar(const std::string& wire,
                                        std::size_t& offset,
                                        std::size_t maximum) {
    // Same operation, with a THREE-digit decimal length prefix.
    // Consider sharing a private helper with parse_llvar.

    if (offset > wire.size() || wire.size() - offset < 3) //Check truncated
        throw ParseError("truncated field");

    char d1 = wire[offset];
    char d2 = wire[offset + 1];
    char d3 = wire[offset + 2];

    if (!std::isdigit(d1) || !std::isdigit(d2) || !std::isdigit(d3)) {
        throw ParseError("non-digit in LLVAR length"); //Check non digits
    }

    auto vLen = wire.substr(offset,3);

    if( std::stoul(vLen) > maximum ){
        throw ParseError("Length exceeds maximum"); //Check oversize
    }

    auto value = wire.substr(offset+3,std::stoul(vLen));

    offset += (3 + std::stoul(vLen));    

    (void)wire;
    (void)offset;
    (void)maximum;
    //throw ParseError("TODO: parse_lllvar");
    return value;
}

std::string hexToBinary(const std::string& hex) {
    std::string binary;
    for (char c : hex) {
        switch (std::toupper(static_cast<unsigned char>(c))) {
            case '0': binary += "0000"; break;
            case '1': binary += "0001"; break;
            case '2': binary += "0010"; break;
            case '3': binary += "0011"; break;
            case '4': binary += "0100"; break;
            case '5': binary += "0101"; break;
            case '6': binary += "0110"; break;
            case '7': binary += "0111"; break;
            case '8': binary += "1000"; break;
            case '9': binary += "1001"; break;
            case 'A': binary += "1010"; break;
            case 'B': binary += "1011"; break;
            case 'C': binary += "1100"; break;
            case 'D': binary += "1101"; break;
            case 'E': binary += "1110"; break;
            case 'F': binary += "1111"; break;
            default:  return "Invalid hex character";
        }
    }
    return binary;
}

Iso8583Parser::PresenceMap Iso8583Parser::parse_bitmaps(
    const std::string& wire, std::size_t& offset) {
    // TODO 3: Decode primary and optional secondary ASCII-hex bitmaps.
    // Validate hex characters and guard every read against truncation.

    if (offset > wire.size() || wire.size() - offset < 16) {
        throw ParseError("Truncated primary bitmap"); //Check truncate
    }

    std::string binary = hexToBinary(wire.substr(offset, 16));
    if (binary == "Invalid hex character") {
        throw ParseError("Invalid hex in primary bitmap");//Check hex
    }
    offset += 16;

    //check sec bitmap
    if (binary[0] == '1') {
        if (wire.size() - offset < 16) {
            throw ParseError("Truncated secondary bitmap");
        }
        std::string secondary = hexToBinary(wire.substr(offset, 16));
        if (secondary == "Invalid hex character") {
            throw ParseError("Invalid hex in secondary bitmap");
        }
        binary += secondary;
        offset += 16;
    }

    PresenceMap map{};
    for (std::size_t i = 0; i < binary.size(); ++i) {
        map[i + 1] = (binary[i] == '1');
    }

    map[1] = false;

    (void)wire;
    (void)offset;
    //throw ParseError("TODO: parse_bitmaps");
    //throw ParseError();
    return map;
}

ParsedMessage Iso8583Parser::parse(const std::string& payload) const {
    ParsedMessage message{};
    std::size_t offset = 0;
    // TODO 5:
    // 1. Extract exactly four bytes of MTI.
    message.mti = parse_fixed(payload, offset, 4);
    for (unsigned char c : message.mti) {
        if (!std::isdigit(c)) {
            throw ParseError("Invalid non-digit in MTI");//digit check
        }
    }

    // 2. Decode bitmap(s).

    message.present = parse_bitmaps(payload, offset);

    for (std::size_t de = 2; de <= 128; ++de) {
            if (!message.present[de]) {
                continue;
            }

            // 3. For each present DE, look up fields_[de].
            const auto& spec = fields_[de];

            // 5. Reject unsupported DEs...
            if (spec.maximum == 0) {
                throw ParseError("Unsupported DE: " + std::to_string(de));
            }

            // 4. Dispatch to FIXED, LLVAR or LLLVAR.
            switch (spec.format) {
                case FieldFormat::fixed:
                    message.fields[de] = parse_fixed(payload, offset, spec.maximum);
                    break;
                case FieldFormat::llvar:
                    message.fields[de] = parse_llvar(payload, offset, spec.maximum);
                    break;
                case FieldFormat::lllvar:
                    message.fields[de] = parse_lllvar(payload, offset, spec.maximum);
                    break;
                default:
                    throw ParseError("Unsupported field format");
            }
        }

        // 5. ...and extra bytes after the last field.
        if (offset != payload.size()) {
            throw ParseError("Extra trailing bytes");
        }

    // 6. Return only a complete ParsedMessage.

    (void)payload;
    //throw ParseError("TODO: parse");

    return message;

}

} // namespace payment_gateway
