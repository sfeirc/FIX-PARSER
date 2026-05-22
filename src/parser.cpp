#include "fix/parser.hpp"

// All Parser methods are defined inline in parser.hpp.
// This translation unit exists as a compilation smoke-test: any error in
// parser.hpp, dispatch_table.hpp, or simd_scanner.hpp surfaces here.

static_assert(sizeof(fix::Parser) >= 1, "fix::Parser must be a complete type");
static_assert(sizeof(fix::ParseResult) > 0, "fix::ParseResult must be non-empty");
