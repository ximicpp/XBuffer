// describe_dump cases beyond bench/slg (checked by the describe_dump_cases
// test, and compiled under every backend by test_schema_describe):
//   - a std::string reached through a member gets a comment, not a broken TU;
//   - a record with a base class and one with overlapping [[no_unique_address]]
//     members get a comment, not a line.
#pragma once

#include "xbuffer.hpp"

#include <cstdint>
#include <string>

namespace sdc {
    struct Named { std::string name; };
    struct CaseRoot { Named named; std::int32_t id; };

    struct Empty {};
    struct Derived : Empty { std::int32_t id; };
    struct Overlap { std::int32_t a; [[no_unique_address]] Empty e; std::int32_t b; };
} // namespace sdc

XBUFFER_RECORD(sdc::Named, name)
XBUFFER_RECORD(sdc::CaseRoot, named, id)
