// m68000_timing40.cpp - mc68040 instruction timing
// references: M68040 User's Manual sec. 10 ("UM"), read from the rendered pages

#include <algorithm>

#include "happymac/cpu/m68k/m68000.hpp"
#include "happymac/cpu/m68k/mc68881.hpp"

#include "m68000_internal.hpp"

namespace happymac {

namespace {

// one cell: ea calculate, then lead + base; bytes keep the tables in l1
struct Cell {
    uint8_t calc;
    uint8_t lead;
    uint8_t base;
    bool present;
};

// seventeen rows; a second column for "T1/T2"; interlock flag
struct Table {
    Cell a[17];
    Cell b[17];
    bool interlocked;
};

// the rows, UM 10.6
enum Row : unsigned {
    kRowDn = 0, kRowAn, kRowIndirect, kRowPostInc, kRowPreDec, kRowDisp,
    kRowPcDisp, kRowAbs, kRowImm, kRowIndexBrief, kRowPcIndexBrief,
    kRowBrXn, kRowBdBrXn, kRowMemPre, kRowMemPreOd, kRowMemPost,
    kRowMemPostOd, kRowCount
};

// ALU
constexpr Table kAlu{{{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {3,0,3,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {10,1,9,true}, {11,1,11,true}, {11,3,8,true}, {12,3,10,true}},
    {{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {3,0,3,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {10,1,9,true}, {11,1,11,true}, {11,3,8,true}, {12,3,10,true}}, false};
// ADDA
constexpr Table kAdda{{{1,0,2,true}, {1,0,1,true}, {1,0,2,true}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {3,2,2,true}, {1,0,2,true}, {1,0,1,true}, {4,0,5,true}, {5,1,5,true}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,12,true}, {11,3,9,true}, {12,3,11,true}},
    {{1,0,2,true}, {1,0,1,true}, {1,0,2,true}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {3,2,2,true}, {1,0,2,true}, {1,0,1,true}, {4,0,5,true}, {5,1,5,true}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,12,true}, {11,3,9,true}, {12,3,11,true}}, false};
// ALUI
constexpr Table kAlui{{{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {0,0,0,false}, {2,1,1,true}, {0,0,0,false}, {3,0,3,true}, {0,0,0,false}, {7,1,6,true}, {8,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}},
    {{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {0,0,0,false}, {2,1,1,true}, {0,0,0,false}, {3,0,3,true}, {0,0,0,false}, {7,1,6,true}, {8,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}}, false};
// QUICK
constexpr Table kQuick{{{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {0,0,0,false}, {1,0,1,true}, {0,0,0,false}, {3,0,3,true}, {0,0,0,false}, {7,1,6,true}, {8,1,7,true}, {10,1,9,true}, {11,1,11,true}, {11,3,8,true}, {12,3,10,true}},
    {{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {0,0,0,false}, {1,0,1,true}, {0,0,0,false}, {3,0,3,true}, {0,0,0,false}, {7,1,6,true}, {8,1,7,true}, {10,1,9,true}, {11,1,11,true}, {11,3,8,true}, {12,3,10,true}}, false};
// ASL
constexpr Table kAsl{{{1,0,3,true}, {0,0,0,false}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {0,0,0,false}, {1,0,3,true}, {0,0,0,false}, {3,0,5,true}, {0,0,0,false}, {7,1,8,true}, {8,1,9,true}, {10,1,11,true}, {11,1,12,true}, {11,3,10,true}, {12,3,11,true}},
    {{1,0,4,true}, {0,0,0,false}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {0,0,0,false}, {1,0,3,true}, {0,0,0,false}, {3,0,5,true}, {0,0,0,false}, {7,1,8,true}, {8,1,9,true}, {10,1,11,true}, {11,1,12,true}, {11,3,10,true}, {12,3,11,true}}, false};
// SHIFT
constexpr Table kShift{{{1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {3,0,4,true}, {0,0,0,false}, {7,1,7,true}, {8,1,8,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}},
    {{1,0,3,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {3,0,4,true}, {0,0,0,false}, {7,1,7,true}, {8,1,8,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}}, false};
// BCHG
constexpr Table kBchg{{{1,0,3,true}, {0,0,0,false}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {2,1,3,true}, {0,0,0,false}, {2,1,3,true}, {0,0,0,false}, {3,0,5,true}, {0,0,0,false}, {7,1,8,true}, {8,1,9,true}, {10,1,11,true}, {11,1,12,true}, {11,3,10,true}, {12,3,11,true}},
    {{1,0,4,true}, {0,0,0,false}, {1,0,4,true}, {1,0,4,true}, {1,0,4,true}, {1,1,4,true}, {0,0,0,false}, {1,1,4,true}, {0,0,0,false}, {3,0,6,true}, {0,0,0,false}, {7,1,9,true}, {8,1,10,true}, {10,1,12,true}, {11,1,13,true}, {11,3,11,true}, {12,3,12,true}}, false};
// BFCHG (interlocked)
constexpr Table kBfchg{{{3,0,6,true}, {0,0,0,false}, {9,2,8,true}, {0,0,0,false}, {0,0,0,false}, {9,2,8,true}, {0,0,0,false}, {9,2,8,true}, {0,0,0,false}, {10,0,11,true}, {0,0,0,false}, {13,1,13,true}, {14,1,14,true}, {16,1,16,true}, {17,1,17,true}, {17,3,15,true}, {18,3,16,true}},
    {{4,0,7,true}, {0,0,0,false}, {9,2,8,true}, {0,0,0,false}, {0,0,0,false}, {9,2,8,true}, {0,0,0,false}, {9,2,8,true}, {0,0,0,false}, {10,0,11,true}, {0,0,0,false}, {13,1,13,true}, {14,1,14,true}, {16,1,16,true}, {17,1,17,true}, {17,3,15,true}, {18,3,16,true}}, true};
// BFEXT (interlocked)
constexpr Table kBfext{{{1,0,4,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {0,0,0,false}, {9,2,7,true}, {10,3,7,true}, {9,2,7,true}, {0,0,0,false}, {10,0,10,true}, {11,1,10,true}, {13,1,12,true}, {14,1,13,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}},
    {{2,0,5,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {0,0,0,false}, {9,2,7,true}, {10,3,7,true}, {9,2,7,true}, {0,0,0,false}, {10,0,10,true}, {11,1,10,true}, {13,1,12,true}, {14,1,13,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}}, true};
// BFFFO (interlocked)
constexpr Table kBfffo{{{3,0,6,true}, {0,0,0,false}, {9,2,9,true}, {0,0,0,false}, {0,0,0,false}, {9,2,9,true}, {10,3,9,true}, {9,2,9,true}, {0,0,0,false}, {10,0,12,true}, {11,1,12,true}, {13,1,14,true}, {14,1,15,true}, {16,1,17,true}, {17,1,18,true}, {17,3,16,true}, {18,3,17,true}},
    {{4,0,7,true}, {0,0,0,false}, {9,2,9,true}, {0,0,0,false}, {0,0,0,false}, {9,2,9,true}, {10,3,9,true}, {9,2,9,true}, {0,0,0,false}, {10,0,12,true}, {11,1,12,true}, {13,1,14,true}, {14,1,15,true}, {16,1,17,true}, {17,1,18,true}, {17,3,16,true}, {18,3,17,true}}, true};
// BFINS (interlocked)
constexpr Table kBfins{{{2,0,5,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {10,0,10,true}, {0,0,0,false}, {13,1,12,true}, {14,1,13,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}},
    {{3,0,6,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {10,0,10,true}, {0,0,0,false}, {13,1,12,true}, {14,1,13,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}}, true};
// BFTST (interlocked)
constexpr Table kBftst{{{1,0,3,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {0,0,0,false}, {9,2,7,true}, {10,3,7,true}, {9,2,7,true}, {0,0,0,false}, {10,0,10,true}, {11,1,10,true}, {13,1,12,true}, {14,1,13,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}},
    {{2,0,4,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {0,0,0,false}, {9,2,7,true}, {10,3,7,true}, {9,2,7,true}, {0,0,0,false}, {10,0,10,true}, {11,1,10,true}, {13,1,12,true}, {14,1,13,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}}, true};
// BTST
constexpr Table kBtst{{{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {3,2,1,true}, {2,1,1,true}, {0,0,0,false}, {3,0,3,true}, {5,1,4,true}, {7,1,6,true}, {8,1,7,true}, {10,1,9,true}, {11,1,10,true}, {11,3,8,true}, {12,3,9,true}},
    {{1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,1,2,true}, {3,2,2,true}, {1,1,2,true}, {0,0,0,false}, {3,0,4,true}, {5,1,5,true}, {6,1,7,true}, {7,1,8,true}, {9,1,10,true}, {10,1,11,true}, {10,3,9,true}, {11,3,10,true}}, false};
// CAS (interlocked)
constexpr Table kCas{{{0,0,0,false}, {0,0,0,false}, {36,6,31,true}, {37,5,31,true}, {37,5,31,true}, {37,5,31,true}, {0,0,0,false}, {36,5,31,true}, {0,0,0,false}, {36,0,36,true}, {0,0,0,false}, {36,1,35,true}, {37,1,36,true}, {42,0,40,true}, {42,1,41,true}, {42,3,38,true}, {42,3,39,true}},
    {{0,0,0,false}, {0,0,0,false}, {36,6,31,true}, {37,5,31,true}, {37,5,31,true}, {37,5,31,true}, {0,0,0,false}, {36,5,31,true}, {0,0,0,false}, {36,0,36,true}, {0,0,0,false}, {36,1,35,true}, {37,1,36,true}, {42,0,40,true}, {42,1,41,true}, {42,3,38,true}, {42,3,39,true}}, true};
// CHK (interlocked)
constexpr Table kChk{{{8,1,7,true}, {0,0,0,false}, {9,2,7,true}, {9,2,7,true}, {9,2,7,true}, {9,2,7,true}, {10,3,7,true}, {9,2,7,true}, {8,1,7,true}, {10,0,10,true}, {11,1,10,true}, {12,1,11,true}, {13,1,12,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}},
    {{8,1,7,true}, {0,0,0,false}, {9,2,7,true}, {9,2,7,true}, {9,2,7,true}, {9,2,7,true}, {10,3,7,true}, {9,2,7,true}, {8,1,7,true}, {10,0,10,true}, {11,1,10,true}, {12,1,11,true}, {13,1,12,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}}, true};
// CHK2 (interlocked)
constexpr Table kChk2{{{0,0,0,false}, {0,0,0,false}, {11,2,9,true}, {0,0,0,false}, {0,0,0,false}, {11,2,9,true}, {12,3,9,true}, {11,2,9,true}, {0,0,0,false}, {13,1,12,true}, {14,2,12,true}, {15,2,13,true}, {16,2,14,true}, {19,2,17,true}, {20,2,18,true}, {20,4,16,true}, {21,4,17,true}},
    {{0,0,0,false}, {0,0,0,false}, {11,2,9,true}, {0,0,0,false}, {0,0,0,false}, {11,2,9,true}, {12,3,9,true}, {11,2,9,true}, {0,0,0,false}, {13,1,12,true}, {14,2,12,true}, {15,2,13,true}, {16,2,14,true}, {19,2,17,true}, {20,2,18,true}, {20,4,16,true}, {21,4,17,true}}, true};
// CLR
constexpr Table kClr{{{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {0,0,0,false}, {3,0,3,true}, {0,0,0,false}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}},
    {{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {0,0,0,false}, {3,0,3,true}, {0,0,0,false}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}}, false};
// CMP
constexpr Table kCmp{{{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {3,0,3,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}},
    {{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {3,0,3,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}}, false};
// CMPA
constexpr Table kCmpa{{{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {3,0,3,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}},
    {{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {3,0,3,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}}, false};
// CMPI
constexpr Table kCmpi{{{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {2,1,1,true}, {0,0,0,false}, {3,0,3,true}, {5,2,4,true}, {6,2,5,true}, {7,2,6,true}, {9,2,8,true}, {10,2,9,true}, {10,4,7,true}, {11,4,8,true}},
    {{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {2,1,1,true}, {0,0,0,false}, {3,0,3,true}, {5,2,4,true}, {6,2,5,true}, {7,2,6,true}, {9,2,8,true}, {10,2,9,true}, {10,4,7,true}, {11,4,8,true}}, false};
// CMP2
constexpr Table kCmp2{{{0,0,0,false}, {0,0,0,false}, {13,2,11,true}, {0,0,0,false}, {0,0,0,false}, {13,2,11,true}, {14,3,11,true}, {13,2,11,true}, {0,0,0,false}, {15,1,14,true}, {16,2,14,true}, {17,2,15,true}, {18,2,16,true}, {21,2,19,true}, {22,2,20,true}, {22,4,18,true}, {23,4,19,true}},
    {{0,0,0,false}, {0,0,0,false}, {13,2,11,true}, {0,0,0,false}, {0,0,0,false}, {13,2,11,true}, {14,3,11,true}, {13,2,11,true}, {0,0,0,false}, {15,1,14,true}, {16,2,14,true}, {17,2,15,true}, {18,2,16,true}, {21,2,19,true}, {22,2,20,true}, {22,4,18,true}, {23,4,19,true}}, false};
// DIVW (interlocked)
constexpr Table kDivw{{{8,0,27,true}, {0,0,0,false}, {8,0,27,true}, {8,0,27,true}, {8,0,27,true}, {8,0,27,true}, {11,3,27,true}, {8,0,27,true}, {8,0,27,true}, {11,0,30,true}, {12,1,30,true}, {13,1,31,true}, {14,1,32,true}, {17,1,35,true}, {18,1,36,true}, {18,3,34,true}, {19,3,35,true}},
    {{8,0,27,true}, {0,0,0,false}, {8,0,27,true}, {8,0,27,true}, {8,0,27,true}, {8,0,27,true}, {11,3,27,true}, {8,0,27,true}, {8,0,27,true}, {11,0,30,true}, {12,1,30,true}, {13,1,31,true}, {14,1,32,true}, {17,1,35,true}, {18,1,36,true}, {18,3,34,true}, {19,3,35,true}}, true};
// DIVL (interlocked)
constexpr Table kDivl{{{9,0,44,true}, {0,0,0,false}, {9,0,44,true}, {9,0,44,true}, {9,0,44,true}, {11,2,44,true}, {12,3,44,true}, {11,2,44,true}, {10,1,44,true}, {12,0,47,true}, {13,1,47,true}, {14,1,48,true}, {15,1,49,true}, {18,1,52,true}, {19,1,53,true}, {19,3,51,true}, {20,3,52,true}},
    {{9,0,44,true}, {0,0,0,false}, {9,0,44,true}, {9,0,44,true}, {9,0,44,true}, {11,2,44,true}, {12,3,44,true}, {11,2,44,true}, {10,1,44,true}, {12,0,47,true}, {13,1,47,true}, {14,1,48,true}, {15,1,49,true}, {18,1,52,true}, {19,1,53,true}, {19,3,51,true}, {20,3,52,true}}, true};
// JMP
constexpr Table kJmp{{{0,0,0,false}, {0,0,0,false}, {3,2,1,true}, {0,0,0,false}, {0,0,0,false}, {4,3,1,true}, {6,5,1,true}, {3,2,1,true}, {0,0,0,false}, {6,0,6,true}, {7,1,6,true}, {8,1,7,true}, {9,1,8,true}, {12,1,11,true}, {12,1,11,true}, {13,3,10,true}, {14,3,11,true}},
    {{0,0,0,false}, {0,0,0,false}, {3,2,1,true}, {0,0,0,false}, {0,0,0,false}, {4,3,1,true}, {6,5,1,true}, {3,2,1,true}, {0,0,0,false}, {6,0,6,true}, {7,1,6,true}, {8,1,7,true}, {9,1,8,true}, {12,1,11,true}, {12,1,11,true}, {13,3,10,true}, {14,3,11,true}}, false};
// JSR
constexpr Table kJsr{{{0,0,0,false}, {0,0,0,false}, {3,2,1,true}, {0,0,0,false}, {0,0,0,false}, {4,3,1,true}, {6,5,1,true}, {3,2,1,true}, {0,0,0,false}, {6,0,6,true}, {7,1,6,true}, {8,1,7,true}, {9,1,8,true}, {12,1,11,true}, {13,1,12,true}, {13,3,10,true}, {14,3,11,true}},
    {{0,0,0,false}, {0,0,0,false}, {3,2,1,true}, {0,0,0,false}, {0,0,0,false}, {4,3,1,true}, {6,5,1,true}, {3,2,1,true}, {0,0,0,false}, {6,0,6,true}, {7,1,6,true}, {8,1,7,true}, {9,1,8,true}, {12,1,11,true}, {13,1,12,true}, {13,3,10,true}, {14,3,11,true}}, false};
// LEA
constexpr Table kLea{{{0,0,0,false}, {0,0,0,false}, {1,0,1,true}, {0,0,0,false}, {0,0,0,false}, {2,1,1,true}, {4,3,1,true}, {1,0,1,true}, {0,0,0,false}, {4,0,4,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}},
    {{0,0,0,false}, {0,0,0,false}, {1,0,1,true}, {0,0,0,false}, {0,0,0,false}, {2,1,1,true}, {4,3,1,true}, {1,0,1,true}, {0,0,0,false}, {4,0,4,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}}, false};
// MFCCR
constexpr Table kMfccr{{{1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {3,0,4,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}},
    {{1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {3,0,4,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}}, false};
// MTCCR
constexpr Table kMtccr{{{1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {3,2,2,true}, {1,0,2,true}, {1,0,2,true}, {3,0,4,true}, {4,1,4,true}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}},
    {{1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {3,2,2,true}, {1,0,2,true}, {1,0,2,true}, {3,0,4,true}, {4,1,4,true}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}}, false};
// MFSR (interlocked)
constexpr Table kMfsr{{{2,1,2,true}, {0,0,0,false}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {0,0,0,false}, {2,1,2,true}, {0,0,0,false}, {4,0,5,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}},
    {{2,1,2,true}, {0,0,0,false}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {0,0,0,false}, {2,1,2,true}, {0,0,0,false}, {4,0,5,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}}, true};
// MTSR (interlocked)
constexpr Table kMtsr{{{9,1,8,true}, {0,0,0,false}, {10,2,8,true}, {10,2,8,true}, {10,2,8,true}, {10,2,8,true}, {11,3,8,true}, {10,2,8,true}, {9,1,8,true}, {11,0,11,true}, {12,1,11,true}, {0,0,0,false}, {14,1,13,true}, {17,1,16,true}, {18,1,17,true}, {18,3,15,true}, {19,3,16,true}},
    {{9,1,8,true}, {0,0,0,false}, {10,2,8,true}, {10,2,8,true}, {10,2,8,true}, {10,2,8,true}, {11,3,8,true}, {10,2,8,true}, {9,1,8,true}, {11,0,11,true}, {12,1,11,true}, {0,0,0,false}, {14,1,13,true}, {17,1,16,true}, {18,1,17,true}, {18,3,15,true}, {19,3,16,true}}, true};
// MOVEAL
constexpr Table kMoveal{{{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {4,0,4,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {10,1,9,true}, {11,1,10,true}, {11,3,8,true}, {12,3,9,true}},
    {{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {4,0,4,true}, {5,1,4,true}, {6,1,5,true}, {7,1,6,true}, {10,1,9,true}, {11,1,10,true}, {11,3,8,true}, {12,3,9,true}}, false};
// MOVEMW (interlocked)
constexpr Table kMovemw{{{0,0,0,false}, {0,0,0,false}, {2,1,1,true}, {0,0,0,false}, {2,1,1,true}, {2,1,1,true}, {0,0,0,false}, {2,1,1,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {11,3,8,true}, {12,3,9,true}, {15,3,12,true}, {16,3,13,true}, {16,5,11,true}, {17,5,12,true}},
    {{0,0,0,false}, {0,0,0,false}, {2,1,1,true}, {0,0,0,false}, {2,1,1,true}, {2,1,1,true}, {0,0,0,false}, {2,1,1,true}, {0,0,0,false}, {9,2,7,true}, {0,0,0,false}, {11,3,8,true}, {12,3,9,true}, {15,3,12,true}, {16,3,13,true}, {16,5,11,true}, {17,5,12,true}}, true};
// MOVEMR (interlocked)
constexpr Table kMovemr{{{0,0,0,false}, {0,0,0,false}, {3,1,2,true}, {3,1,2,true}, {0,0,0,false}, {3,1,2,true}, {4,2,2,true}, {3,1,2,true}, {0,0,0,false}, {10,2,8,true}, {11,3,8,true}, {12,3,9,true}, {13,3,10,true}, {16,3,13,true}, {17,3,14,true}, {17,5,12,true}, {18,5,13,true}},
    {{0,0,0,false}, {0,0,0,false}, {3,1,2,true}, {3,1,2,true}, {0,0,0,false}, {3,1,2,true}, {4,2,2,true}, {3,1,2,true}, {0,0,0,false}, {10,2,8,true}, {11,3,8,true}, {12,3,9,true}, {13,3,10,true}, {16,3,13,true}, {17,3,14,true}, {17,5,12,true}, {18,5,13,true}}, true};
// MOVESA (interlocked)
constexpr Table kMovesa{{{0,0,0,false}, {0,0,0,false}, {28,4,24,true}, {28,4,24,true}, {17,2,15,true}, {29,4,24,true}, {0,0,0,false}, {17,2,15,true}, {0,0,0,false}, {29,1,27,true}, {0,0,0,false}, {21,2,19,true}, {22,2,20,true}, {35,2,32,true}, {31,2,29,true}, {36,4,31,true}, {32,4,28,true}},
    {{0,0,0,false}, {0,0,0,false}, {28,4,24,true}, {28,4,24,true}, {17,2,15,true}, {29,4,24,true}, {0,0,0,false}, {17,2,15,true}, {0,0,0,false}, {29,1,27,true}, {0,0,0,false}, {21,2,19,true}, {22,2,20,true}, {35,2,32,true}, {31,2,29,true}, {36,4,31,true}, {32,4,28,true}}, true};
// MOVESD (interlocked)
constexpr Table kMovesd{{{0,0,0,false}, {0,0,0,false}, {20,4,19,true}, {20,4,19,true}, {11,0,12,true}, {21,4,19,true}, {0,0,0,false}, {11,4,10,true}, {0,0,0,false}, {21,1,22,true}, {0,0,0,false}, {15,2,14,true}, {16,2,15,true}, {26,2,27,true}, {23,2,24,true}, {27,4,26,true}, {24,4,23,true}},
    {{0,0,0,false}, {0,0,0,false}, {20,4,19,true}, {20,4,19,true}, {11,0,12,true}, {21,4,19,true}, {0,0,0,false}, {11,4,10,true}, {0,0,0,false}, {21,1,22,true}, {0,0,0,false}, {15,2,14,true}, {16,2,15,true}, {26,2,27,true}, {23,2,24,true}, {27,4,26,true}, {24,4,23,true}}, true};
// MOVESW (interlocked)
constexpr Table kMovesw{{{0,0,0,false}, {0,0,0,false}, {13,4,9,true}, {13,4,9,true}, {11,2,9,true}, {14,4,9,true}, {0,0,0,false}, {11,2,9,true}, {0,0,0,false}, {14,1,12,true}, {0,0,0,false}, {15,2,13,true}, {16,2,14,true}, {21,2,17,true}, {20,2,18,true}, {21,4,16,true}, {21,4,17,true}},
    {{0,0,0,false}, {0,0,0,false}, {13,4,9,true}, {13,4,9,true}, {11,2,9,true}, {14,4,9,true}, {0,0,0,false}, {11,2,9,true}, {0,0,0,false}, {14,1,12,true}, {0,0,0,false}, {15,2,13,true}, {16,2,14,true}, {21,2,17,true}, {20,2,18,true}, {21,4,16,true}, {21,4,17,true}}, true};
// MULS
constexpr Table kMuls{{{1,0,16,true}, {0,0,0,false}, {1,0,16,true}, {1,0,16,true}, {1,0,16,true}, {1,0,16,true}, {3,2,16,true}, {1,0,16,true}, {1,0,16,true}, {3,0,18,true}, {5,1,19,true}, {6,1,20,true}, {7,1,21,true}, {9,1,23,true}, {10,1,24,true}, {10,3,22,true}, {11,3,23,true}},
    {{1,0,20,true}, {0,0,0,false}, {1,0,20,true}, {1,0,20,true}, {1,0,20,true}, {2,0,20,true}, {3,2,20,true}, {2,0,20,true}, {1,0,20,true}, {3,0,22,true}, {5,1,23,true}, {6,1,24,true}, {7,1,25,true}, {9,1,27,true}, {10,1,28,true}, {10,3,26,true}, {11,3,27,true}}, false};
// MULU
constexpr Table kMulu{{{1,0,14,true}, {0,0,0,false}, {1,0,14,true}, {1,0,14,true}, {1,0,14,true}, {1,0,14,true}, {3,0,14,true}, {1,0,14,true}, {1,0,14,true}, {3,0,16,true}, {5,1,17,true}, {6,1,18,true}, {7,1,19,true}, {9,1,21,true}, {10,1,22,true}, {10,3,20,true}, {11,3,21,true}},
    {{1,0,20,true}, {0,0,0,false}, {1,0,20,true}, {1,0,20,true}, {1,0,20,true}, {2,0,20,true}, {3,0,20,true}, {2,0,20,true}, {1,0,20,true}, {3,0,22,true}, {5,1,23,true}, {6,1,24,true}, {7,1,25,true}, {9,1,27,true}, {10,1,28,true}, {10,3,26,true}, {11,3,27,true}}, false};
// NBCD
constexpr Table kNbcd{{{1,0,3,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {3,0,4,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {9,1,9,true}, {10,1,10,true}, {10,3,8,true}, {11,3,9,true}},
    {{1,0,3,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {3,0,4,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {9,1,9,true}, {10,1,10,true}, {10,3,8,true}, {11,3,9,true}}, false};
// NEG
constexpr Table kNeg{{{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {0,0,0,false}, {3,0,3,true}, {0,0,0,false}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}},
    {{1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {0,0,0,false}, {1,0,1,true}, {0,0,0,false}, {3,0,3,true}, {0,0,0,false}, {6,1,5,true}, {7,1,6,true}, {9,1,8,true}, {10,1,9,true}, {10,3,7,true}, {11,3,8,true}}, false};
// PEA
constexpr Table kPea{{{0,0,0,false}, {0,0,0,false}, {2,1,1,true}, {0,0,0,false}, {0,0,0,false}, {2,1,1,true}, {4,3,1,true}, {2,1,1,true}, {0,0,0,false}, {4,1,3,true}, {6,2,4,true}, {7,2,5,true}, {8,2,6,true}, {10,2,8,true}, {11,2,9,true}, {11,4,7,true}, {12,4,8,true}},
    {{0,0,0,false}, {0,0,0,false}, {2,1,1,true}, {0,0,0,false}, {0,0,0,false}, {2,1,1,true}, {4,3,1,true}, {2,1,1,true}, {0,0,0,false}, {4,1,3,true}, {6,2,4,true}, {7,2,5,true}, {8,2,6,true}, {10,2,8,true}, {11,2,9,true}, {11,4,7,true}, {12,4,8,true}}, false};
// ROT
constexpr Table kRot{{{1,0,3,true}, {0,0,0,false}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {0,0,0,false}, {1,0,3,true}, {0,0,0,false}, {3,0,5,true}, {0,0,0,false}, {6,1,7,true}, {7,1,8,true}, {9,1,10,true}, {10,1,11,true}, {10,3,9,true}, {11,3,10,true}},
    {{1,0,4,true}, {0,0,0,false}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {1,0,3,true}, {0,0,0,false}, {1,0,3,true}, {0,0,0,false}, {3,0,5,true}, {0,0,0,false}, {6,1,7,true}, {7,1,8,true}, {9,1,10,true}, {10,1,11,true}, {10,3,9,true}, {11,3,10,true}}, false};
// ROX
constexpr Table kRox{{{1,0,5,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {3,0,4,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {9,1,9,true}, {10,1,10,true}, {10,3,8,true}, {11,3,9,true}},
    {{1,0,6,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {3,0,4,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {9,1,9,true}, {10,1,10,true}, {10,3,8,true}, {11,3,9,true}}, false};
// SCC
constexpr Table kScc{{{1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {4,0,5,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}},
    {{1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {1,0,2,true}, {0,0,0,false}, {1,0,2,true}, {0,0,0,false}, {4,0,5,true}, {0,0,0,false}, {6,1,6,true}, {7,1,7,true}, {10,1,10,true}, {11,1,11,true}, {11,3,9,true}, {12,3,10,true}}, false};
// SUBA
constexpr Table kSuba{{{1,0,1,true}, {1,0,2,true}, {1,0,2,true}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {3,2,2,true}, {1,0,2,true}, {1,0,2,true}, {4,0,5,true}, {5,1,5,true}, {6,1,6,true}, {7,1,7,true}, {9,1,9,true}, {10,1,10,true}, {10,3,8,true}, {11,3,9,true}},
    {{1,0,1,true}, {1,0,2,true}, {1,0,2,true}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {3,2,2,true}, {1,0,2,true}, {1,0,2,true}, {4,0,5,true}, {5,1,5,true}, {6,1,6,true}, {7,1,7,true}, {9,1,9,true}, {10,1,10,true}, {10,3,8,true}, {11,3,9,true}}, false};
// TAS (interlocked)
constexpr Table kTas{{{1,0,2,true}, {0,0,0,false}, {26,2,24,true}, {26,2,24,true}, {26,2,24,true}, {26,2,24,true}, {0,0,0,false}, {26,2,24,true}, {0,0,0,false}, {27,0,27,true}, {0,0,0,false}, {30,1,28,true}, {31,1,29,true}, {33,0,33,true}, {35,0,34,true}, {34,3,31,true}, {36,3,32,true}},
    {{1,0,2,true}, {0,0,0,false}, {26,2,24,true}, {26,2,24,true}, {26,2,24,true}, {26,2,24,true}, {0,0,0,false}, {26,2,24,true}, {0,0,0,false}, {27,0,27,true}, {0,0,0,false}, {30,1,28,true}, {31,1,29,true}, {33,0,33,true}, {35,0,34,true}, {34,3,31,true}, {36,3,32,true}}, true};
// FPBW
constexpr Table kFpbw{{{2,1,2,true}, {0,0,0,false}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {4,2,2,true}, {3,1,2,true}, {5,3,2,true}, {5,0,5,true}, {6,1,5,true}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{2,1,2,true}, {0,0,0,false}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {4,2,2,true}, {3,1,2,true}, {5,3,2,true}, {5,0,5,true}, {6,1,5,true}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// FPL
constexpr Table kFpl{{{2,1,2,true}, {0,0,0,false}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {4,2,2,true}, {3,1,2,true}, {3,1,2,true}, {5,0,5,true}, {6,1,5,true}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{2,1,2,true}, {0,0,0,false}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {4,2,2,true}, {3,1,2,true}, {3,1,2,true}, {5,0,5,true}, {6,1,5,true}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// FPS
constexpr Table kFps{{{2,1,2,true}, {0,0,0,false}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {4,2,2,true}, {3,1,2,true}, {3,1,2,true}, {5,0,5,true}, {6,1,5,true}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{2,1,2,true}, {0,0,0,false}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {4,2,2,true}, {3,1,2,true}, {3,1,2,true}, {5,0,5,true}, {6,1,5,true}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// FPD
constexpr Table kFpd{{{0,0,0,false}, {0,0,0,false}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {4,1,3,true}, {3,1,2,true}, {4,2,2,true}, {5,0,5,true}, {6,0,6,true}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{0,0,0,false}, {0,0,0,false}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {2,0,2,true}, {4,1,3,true}, {3,1,2,true}, {4,2,2,true}, {5,0,5,true}, {6,0,6,true}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// FPX
constexpr Table kFpx{{{0,0,0,false}, {2,1,2,true}, {3,0,3,true}, {3,0,3,true}, {3,0,3,true}, {3,0,3,true}, {5,1,4,true}, {4,1,3,true}, {5,2,3,true}, {6,0,6,true}, {7,0,7,true}, {8,1,7,true}, {9,1,8,true}, {12,1,11,true}, {13,1,12,true}, {13,3,10,true}, {14,3,11,true}},
    {{0,0,0,false}, {2,1,2,true}, {3,0,3,true}, {3,0,3,true}, {3,0,3,true}, {3,0,3,true}, {5,1,4,true}, {4,1,3,true}, {5,2,3,true}, {6,0,6,true}, {7,0,7,true}, {8,1,7,true}, {9,1,8,true}, {12,1,11,true}, {13,1,12,true}, {13,3,10,true}, {14,3,11,true}}, false};
// FMOUTI
constexpr Table kFmouti{{{9,9,3,true}, {0,0,0,false}, {8,9,2,true}, {8,9,2,true}, {8,9,2,true}, {8,9,2,true}, {0,0,0,false}, {8,9,2,true}, {0,0,0,false}, {8,6,5,true}, {0,0,0,false}, {7,4,6,true}, {8,4,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{9,9,3,true}, {0,0,0,false}, {8,9,2,true}, {8,9,2,true}, {8,9,2,true}, {8,9,2,true}, {0,0,0,false}, {8,9,2,true}, {0,0,0,false}, {8,6,5,true}, {0,0,0,false}, {7,4,6,true}, {8,4,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// FMOUTS
constexpr Table kFmouts{{{2,1,3,true}, {0,0,0,false}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {0,0,0,false}, {3,1,2,true}, {0,0,0,false}, {5,0,5,true}, {0,0,0,false}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{2,1,3,true}, {0,0,0,false}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {2,1,2,true}, {0,0,0,false}, {3,1,2,true}, {0,0,0,false}, {5,0,5,true}, {0,0,0,false}, {7,1,6,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// FMOUTX
constexpr Table kFmoutx{{{0,0,0,false}, {0,0,0,false}, {4,1,3,true}, {4,1,3,true}, {4,1,3,true}, {4,1,3,true}, {0,0,0,false}, {4,1,3,true}, {0,0,0,false}, {6,0,6,true}, {0,0,0,false}, {8,1,7,true}, {9,1,8,true}, {12,1,11,true}, {13,1,12,true}, {13,3,10,true}, {14,3,11,true}},
    {{0,0,0,false}, {0,0,0,false}, {4,1,3,true}, {4,1,3,true}, {4,1,3,true}, {4,1,3,true}, {0,0,0,false}, {4,1,3,true}, {0,0,0,false}, {6,0,6,true}, {0,0,0,false}, {8,1,7,true}, {9,1,8,true}, {12,1,11,true}, {13,1,12,true}, {13,3,10,true}, {14,3,11,true}}, false};
// FMCTL
constexpr Table kFmctl{{{2,1,2,true}, {2,1,2,true}, {4,2,3,true}, {4,2,3,true}, {5,3,3,true}, {4,2,3,true}, {5,4,3,true}, {4,2,3,true}, {4,2,3,true}, {5,0,6,true}, {6,1,6,true}, {7,1,7,true}, {8,1,8,true}, {11,1,11,true}, {12,1,13,true}, {12,3,10,true}, {13,3,12,true}},
    {{2,1,2,true}, {2,1,2,true}, {4,2,3,true}, {4,2,3,true}, {5,3,3,true}, {4,2,3,true}, {5,4,3,true}, {4,2,3,true}, {4,2,3,true}, {5,0,6,true}, {6,1,6,true}, {7,1,7,true}, {8,1,8,true}, {11,1,11,true}, {12,1,13,true}, {12,3,10,true}, {13,3,12,true}}, false};
// FMOVEM
constexpr Table kFmovem{{{0,0,0,false}, {0,0,0,false}, {17,2,15,true}, {17,2,15,true}, {16,1,15,true}, {17,2,15,true}, {0,0,0,false}, {19,3,15,true}, {19,1,17,true}, {19,0,18,true}, {20,1,18,true}, {20,1,19,true}, {21,1,20,true}, {25,1,23,true}, {25,1,24,true}, {26,3,22,true}, {26,3,23,true}},
    {{0,0,0,false}, {0,0,0,false}, {17,2,15,true}, {17,2,15,true}, {16,1,15,true}, {17,2,15,true}, {0,0,0,false}, {19,3,15,true}, {19,1,17,true}, {19,0,18,true}, {20,1,18,true}, {20,1,19,true}, {21,1,20,true}, {25,1,23,true}, {25,1,24,true}, {26,3,22,true}, {26,3,23,true}}, false};
// FSCC
constexpr Table kFscc{{{5,0,6,true}, {0,0,0,false}, {4,0,5,true}, {6,2,5,true}, {6,2,5,true}, {4,0,5,true}, {0,0,0,false}, {4,0,5,true}, {0,0,0,false}, {7,0,8,true}, {0,0,0,false}, {9,1,9,true}, {10,1,10,true}, {13,1,13,true}, {14,1,14,true}, {14,3,12,true}, {15,3,13,true}},
    {{5,0,6,true}, {0,0,0,false}, {4,0,5,true}, {6,2,5,true}, {6,2,5,true}, {4,0,5,true}, {0,0,0,false}, {4,0,5,true}, {0,0,0,false}, {7,0,8,true}, {0,0,0,false}, {9,1,9,true}, {10,1,10,true}, {13,1,13,true}, {14,1,14,true}, {14,3,12,true}, {15,3,13,true}}, false};
// FSAVE0
constexpr Table kFsave0{{{0,0,0,false}, {0,0,0,false}, {12,1,11,true}, {0,0,0,false}, {11,0,11,true}, {12,1,11,true}, {0,0,0,false}, {13,1,11,true}, {0,0,0,false}, {13,0,13,true}, {0,0,0,false}, {16,1,14,true}, {17,1,15,true}, {19,1,18,true}, {21,1,19,true}, {20,3,17,true}, {22,3,18,true}},
    {{0,0,0,false}, {0,0,0,false}, {12,1,11,true}, {0,0,0,false}, {11,0,11,true}, {12,1,11,true}, {0,0,0,false}, {13,1,11,true}, {0,0,0,false}, {13,0,13,true}, {0,0,0,false}, {16,1,14,true}, {17,1,15,true}, {19,1,18,true}, {21,1,19,true}, {20,3,17,true}, {22,3,18,true}}, false};
// FSAVE1
constexpr Table kFsave1{{{0,0,0,false}, {0,0,0,false}, {33,1,32,true}, {0,0,0,false}, {32,0,32,true}, {33,1,32,true}, {0,0,0,false}, {34,1,32,true}, {0,0,0,false}, {34,0,34,true}, {0,0,0,false}, {37,1,35,true}, {38,1,36,true}, {40,1,39,true}, {42,1,40,true}, {41,3,38,true}, {46,3,42,true}},
    {{0,0,0,false}, {0,0,0,false}, {33,1,32,true}, {0,0,0,false}, {32,0,32,true}, {33,1,32,true}, {0,0,0,false}, {34,1,32,true}, {0,0,0,false}, {34,0,34,true}, {0,0,0,false}, {37,1,35,true}, {38,1,36,true}, {40,1,39,true}, {42,1,40,true}, {41,3,38,true}, {46,3,42,true}}, false};
// FSAVE2
constexpr Table kFsave2{{{0,0,0,false}, {0,0,0,false}, {50,1,49,true}, {0,0,0,false}, {49,0,49,true}, {50,1,49,true}, {0,0,0,false}, {51,1,49,true}, {0,0,0,false}, {51,0,51,true}, {0,0,0,false}, {54,1,52,true}, {55,1,53,true}, {57,1,56,true}, {59,1,57,true}, {58,3,55,true}, {65,3,61,true}},
    {{0,0,0,false}, {0,0,0,false}, {50,1,49,true}, {0,0,0,false}, {49,0,49,true}, {50,1,49,true}, {0,0,0,false}, {51,1,49,true}, {0,0,0,false}, {51,0,51,true}, {0,0,0,false}, {54,1,52,true}, {55,1,53,true}, {57,1,56,true}, {59,1,57,true}, {58,3,55,true}, {65,3,61,true}}, false};
// FREST0
constexpr Table kFrest0{{{0,0,0,false}, {0,0,0,false}, {13,1,12,true}, {13,1,12,true}, {0,0,0,false}, {13,1,12,true}, {0,0,0,false}, {14,1,12,true}, {0,0,0,false}, {14,0,14,true}, {0,0,0,false}, {16,1,14,true}, {17,1,15,true}, {20,1,19,true}, {21,1,19,true}, {21,3,18,true}, {22,3,19,true}},
    {{0,0,0,false}, {0,0,0,false}, {13,1,12,true}, {13,1,12,true}, {0,0,0,false}, {13,1,12,true}, {0,0,0,false}, {14,1,12,true}, {0,0,0,false}, {14,0,14,true}, {0,0,0,false}, {16,1,14,true}, {17,1,15,true}, {20,1,19,true}, {21,1,19,true}, {21,3,18,true}, {22,3,19,true}}, false};
// FREST1
constexpr Table kFrest1{{{0,0,0,false}, {0,0,0,false}, {26,1,25,true}, {26,1,25,true}, {0,0,0,false}, {26,1,25,true}, {0,0,0,false}, {27,1,25,true}, {0,0,0,false}, {27,0,27,true}, {0,0,0,false}, {29,1,27,true}, {30,1,28,true}, {33,1,32,true}, {34,1,32,true}, {34,3,31,true}, {35,3,31,true}},
    {{0,0,0,false}, {0,0,0,false}, {26,1,25,true}, {26,1,25,true}, {0,0,0,false}, {26,1,25,true}, {0,0,0,false}, {27,1,25,true}, {0,0,0,false}, {27,0,27,true}, {0,0,0,false}, {29,1,27,true}, {30,1,28,true}, {33,1,32,true}, {34,1,32,true}, {34,3,31,true}, {35,3,31,true}}, false};
// FREST2
constexpr Table kFrest2{{{0,0,0,false}, {0,0,0,false}, {40,1,39,true}, {40,1,39,true}, {0,0,0,false}, {40,1,39,true}, {0,0,0,false}, {41,1,39,true}, {0,0,0,false}, {41,0,41,true}, {0,0,0,false}, {43,1,41,true}, {44,1,42,true}, {47,1,46,true}, {48,1,46,true}, {48,3,45,true}, {49,3,45,true}},
    {{0,0,0,false}, {0,0,0,false}, {40,1,39,true}, {40,1,39,true}, {0,0,0,false}, {40,1,39,true}, {0,0,0,false}, {41,1,39,true}, {0,0,0,false}, {41,0,41,true}, {0,0,0,false}, {43,1,41,true}, {44,1,42,true}, {47,1,46,true}, {48,1,46,true}, {48,3,45,true}, {49,3,45,true}}, false};
// MV0
constexpr Table kMv0{{{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {3,0,3,true}, {5,1,4,true}, {7,1,6,true}, {7,1,6,true}, {10,1,9,true}, {11,1,10,true}, {11,3,8,true}, {12,3,9,true}},
    {{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {3,0,3,true}, {5,1,4,true}, {7,1,6,true}, {7,1,6,true}, {10,1,9,true}, {11,1,10,true}, {11,3,8,true}, {12,3,9,true}}, false};
// MV1
constexpr Table kMv1{{{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {4,0,4,true}, {5,1,4,true}, {7,1,6,true}, {7,1,6,true}, {10,1,9,true}, {11,1,10,true}, {11,3,8,true}, {12,3,9,true}},
    {{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {1,0,1,true}, {1,0,1,true}, {4,0,4,true}, {5,1,4,true}, {7,1,6,true}, {7,1,6,true}, {10,1,9,true}, {11,1,10,true}, {11,3,8,true}, {12,3,9,true}}, false};
// MV2
constexpr Table kMv2{{{1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {2,1,1,true}, {2,1,1,true}, {5,0,5,true}, {6,1,5,true}, {8,1,7,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {2,1,1,true}, {2,1,1,true}, {5,0,5,true}, {6,1,5,true}, {8,1,7,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// MV3
constexpr Table kMv3{{{1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {2,1,1,true}, {2,1,1,true}, {5,0,5,true}, {6,1,5,true}, {8,1,7,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {3,2,1,true}, {2,1,1,true}, {2,1,1,true}, {5,0,5,true}, {6,1,5,true}, {8,1,7,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// MV4
constexpr Table kMv4{{{1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {4,3,1,true}, {2,1,1,true}, {2,1,1,true}, {5,0,5,true}, {6,1,5,true}, {8,1,7,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {4,3,1,true}, {2,1,1,true}, {2,1,1,true}, {5,0,5,true}, {6,1,5,true}, {8,1,7,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// MV5
constexpr Table kMv5{{{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {4,3,1,true}, {2,1,1,true}, {2,1,1,true}, {5,0,5,true}, {6,1,5,true}, {8,1,7,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}},
    {{1,0,1,true}, {1,0,1,true}, {1,0,1,true}, {2,1,1,true}, {2,1,1,true}, {2,1,1,true}, {4,3,1,true}, {2,1,1,true}, {2,1,1,true}, {5,0,5,true}, {6,1,5,true}, {8,1,7,true}, {8,1,7,true}, {11,1,10,true}, {12,1,11,true}, {12,3,9,true}, {13,3,10,true}}, false};
// MV6
constexpr Table kMv6{{{3,0,3,true}, {3,0,3,true}, {4,0,4,true}, {4,0,4,true}, {4,0,4,true}, {4,0,4,true}, {8,4,4,true}, {4,0,4,true}, {3,0,3,true}, {8,0,8,true}, {9,1,8,true}, {11,1,10,true}, {11,1,10,true}, {14,1,13,true}, {15,1,14,true}, {15,3,12,true}, {16,3,13,true}},
    {{3,0,3,true}, {3,0,3,true}, {4,0,4,true}, {4,0,4,true}, {4,0,4,true}, {4,0,4,true}, {8,4,4,true}, {4,0,4,true}, {3,0,3,true}, {8,0,8,true}, {9,1,8,true}, {11,1,10,true}, {11,1,10,true}, {14,1,13,true}, {15,1,14,true}, {15,3,12,true}, {16,3,13,true}}, false};
// MV7
constexpr Table kMv7{{{7,1,6,true}, {7,1,6,true}, {7,1,6,true}, {7,1,6,true}, {7,1,6,true}, {7,1,6,true}, {10,4,6,true}, {7,1,6,true}, {7,1,6,true}, {10,0,10,true}, {11,1,10,true}, {13,1,12,true}, {13,1,12,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}},
    {{7,1,6,true}, {7,1,6,true}, {7,1,6,true}, {7,1,6,true}, {7,1,6,true}, {7,1,6,true}, {10,4,6,true}, {7,1,6,true}, {7,1,6,true}, {10,0,10,true}, {11,1,10,true}, {13,1,12,true}, {13,1,12,true}, {16,1,15,true}, {17,1,16,true}, {17,3,14,true}, {18,3,15,true}}, false};
// MV8
constexpr Table kMv8{{{10,1,9,true}, {10,1,9,true}, {10,1,9,true}, {10,1,9,true}, {10,1,9,true}, {10,1,9,true}, {13,4,9,true}, {10,1,9,true}, {10,1,9,true}, {13,0,13,true}, {14,1,13,true}, {16,1,15,true}, {16,1,15,true}, {19,1,18,true}, {20,1,19,true}, {20,3,17,true}, {21,3,18,true}},
    {{10,1,9,true}, {10,1,9,true}, {10,1,9,true}, {10,1,9,true}, {10,1,9,true}, {10,1,9,true}, {13,4,9,true}, {10,1,9,true}, {10,1,9,true}, {13,0,13,true}, {14,1,13,true}, {16,1,15,true}, {16,1,15,true}, {19,1,18,true}, {20,1,19,true}, {20,3,17,true}, {21,3,18,true}}, false};
// MV9
constexpr Table kMv9{{{11,1,10,true}, {11,1,10,true}, {11,1,10,true}, {11,1,10,true}, {11,1,10,true}, {11,1,10,true}, {14,4,10,true}, {11,1,10,true}, {11,1,10,true}, {14,0,14,true}, {15,1,14,true}, {17,1,16,true}, {17,1,16,true}, {20,1,19,true}, {21,1,20,true}, {21,3,18,true}, {22,3,19,true}},
    {{11,1,10,true}, {11,1,10,true}, {11,1,10,true}, {11,1,10,true}, {11,1,10,true}, {11,1,10,true}, {14,4,10,true}, {11,1,10,true}, {11,1,10,true}, {14,0,14,true}, {15,1,14,true}, {17,1,16,true}, {17,1,16,true}, {20,1,19,true}, {21,1,20,true}, {21,3,18,true}, {22,3,19,true}}, false};
// MV10
constexpr Table kMv10{{{11,3,8,true}, {11,3,8,true}, {11,3,8,true}, {11,3,8,true}, {11,3,8,true}, {11,3,8,true}, {14,6,8,true}, {11,3,8,true}, {11,3,8,true}, {14,0,14,true}, {15,1,14,true}, {17,1,16,true}, {17,1,16,true}, {20,1,19,true}, {21,1,20,true}, {21,3,18,true}, {22,3,19,true}},
    {{11,3,8,true}, {11,3,8,true}, {11,3,8,true}, {11,3,8,true}, {11,3,8,true}, {11,3,8,true}, {14,6,8,true}, {11,3,8,true}, {11,3,8,true}, {14,0,14,true}, {15,1,14,true}, {17,1,16,true}, {17,1,16,true}, {20,1,19,true}, {21,1,20,true}, {21,3,18,true}, {22,3,19,true}}, false};
// MV11
constexpr Table kMv11{{{12,3,9,true}, {12,3,9,true}, {12,3,9,true}, {12,3,9,true}, {12,3,9,true}, {12,3,9,true}, {15,6,9,true}, {12,3,9,true}, {12,3,9,true}, {15,0,15,true}, {16,1,15,true}, {18,1,17,true}, {18,1,17,true}, {21,1,20,true}, {22,1,21,true}, {22,3,19,true}, {23,3,20,true}},
    {{12,3,9,true}, {12,3,9,true}, {12,3,9,true}, {12,3,9,true}, {12,3,9,true}, {12,3,9,true}, {15,6,9,true}, {12,3,9,true}, {12,3,9,true}, {15,0,15,true}, {16,1,15,true}, {18,1,17,true}, {18,1,17,true}, {21,1,20,true}, {22,1,21,true}, {22,3,19,true}, {23,3,20,true}}, false};

constexpr Cell kNone{0, 0, 0, false};
constexpr Cell c(unsigned calc, unsigned lead, unsigned base) {
    return Cell{uint8_t(calc), uint8_t(lead), uint8_t(base), true};
}

// the MOVE tables by destination, UM 10.4
constexpr const Table* kMoveByDestination[12] = {
    &kMv0, &kMv1, &kMv2, &kMv3, &kMv4, &kMv5,
    &kMv6, &kMv7, &kMv8, &kMv9, &kMv10, &kMv11,
};

}  // namespace

unsigned M68000::eaRow040(unsigned mode, unsigned reg, unsigned which) const {
    switch (mode) {
        case 0: return kRowDn;
        case 1: return kRowAn;
        case 2: return kRowIndirect;
        case 3: return kRowPostInc;
        case 4: return kRowPreDec;
        case 5: return kRowDisp;
        case 6:
            timingImpure040_ = true;
            return which < eaRowCount040_ ? eaRows040_[which] : unsigned(kRowIndexBrief);
        default: break;
    }
    switch (reg) {
        case 0: case 1: return kRowAbs;
        case 2: return kRowPcDisp;
        case 3: {
            timingImpure040_ = true;
            const unsigned r = which < eaRowCount040_ ? eaRows040_[which]
                                                      : unsigned(kRowPcIndexBrief);
            return r == kRowIndexBrief ? unsigned(kRowPcIndexBrief) : r;
        }
        default: return kRowImm;
    }
}

namespace {

M68000::Timing040 fromCell(const Cell& cell, bool interlocked, bool pcFull) {
    M68000::Timing040 t;
    if (!cell.present) return t;
    t.valid = true;
    t.calc = cell.calc;
    t.lead = cell.lead;
    t.base = cell.base;
    t.interlocked = interlocked;
    // BR = PC adds 1 and 1L (UM 10.1)
    if (pcFull) {
        t.calc += 1;
        t.lead += 1;
    }
    return t;
}

M68000::Timing040 misc(unsigned calc, unsigned lead, unsigned base,
                       bool interlocked = false) {
    M68000::Timing040 t;
    t.valid = true;
    t.calc = calc;
    t.lead = lead;
    t.base = base;
    t.interlocked = interlocked;
    return t;
}

bool fullRow(unsigned row) { return row >= kRowBrXn; }

}  // namespace

M68000::Timing040 M68000::fromTable040(const void* tablePtr, unsigned row,
                                       bool second, unsigned which) const {
    const Table& table = *static_cast<const Table*>(tablePtr);
    const Cell& cell = second ? table.b[row] : table.a[row];
    const bool pcFull = fullRow(row) && which < eaRowCount040_ && eaPc040_[which];
    return fromCell(cell, table.interlocked, pcFull);
}

M68000::Timing040 M68000::mc68040Timing() const {
    const uint16_t opcode = s_.instructionRegister;
    const uint16_t second = s_.secondWord;
    const unsigned line = (opcode >> 12) & 0xFu;
    const unsigned mode = (opcode >> 3) & 7u;
    const unsigned reg = opcode & 7u;
    const unsigned sizeField = (opcode >> 6) & 3u;
    auto ea = [&](const Table& t, bool alt = false) {
        return fromTable040(&t, eaRow040(mode, reg, 0), alt, 0);
    };

    // --- move, 10.4 ---
    if (line == 1 || line == 2 || line == 3) {
        const unsigned dstMode = (opcode >> 6) & 7u;
        const unsigned dstReg = (opcode >> 9) & 7u;
        const unsigned srcRow = eaRow040(mode, reg, 0);
        if (dstMode == 1u) {
            // MOVEA.L, 10.6; MOVEA.W adds one
            Timing040 t = fromTable040(&kMoveal, srcRow, false, 0);
            if (line == 3 && srcRow != kRowDn && srcRow != kRowImm) t.base += 1;
            return t;
        }
        const unsigned srcIndexed = (mode == 6u || (mode == 7u && reg == 3u)) ? 1u : 0u;
        unsigned column = 0;
        switch (dstMode) {
            case 0: column = 0; break;
            case 2: column = 1; break;
            case 3: column = 2; break;
            case 4: column = 3; break;
            case 5: column = 4; break;
            case 6: {
                timingImpure040_ = true;
                const unsigned r = srcIndexed < eaRowCount040_
                                       ? eaRows040_[srcIndexed] : unsigned(kRowIndexBrief);
                column = r == kRowIndexBrief ? 6u
                       : (r == kRowBrXn || r == kRowBdBrXn) ? 7u
                       : 8u + (r - kRowMemPre);
                break;
            }
            default: column = 5; break;   // (xxx).W, (xxx).L
        }
        (void)dstReg;
        return fromTable040(kMoveByDestination[column], srcRow, false, 0);
    }

    // --- moveq ---
    if (line == 7) return misc(1, 0, 1);

    // --- line 0 ---
    if (line == 0) {
        if ((opcode & 0x0100u) && mode == 1u) {                    // MOVEP
            const bool toMemory = (opcode & 0x0080u) != 0;
            const bool longForm = (opcode & 0x0040u) != 0;
            if (toMemory) return longForm ? misc(13, 2, 11, true) : misc(11, 2, 9, true);
            return longForm ? misc(8, 2, 8, true) : misc(4, 2, 5, true);
        }
        if ((opcode & 0x0100u) || (opcode & 0xFF00u) == 0x0800u) {
            const bool dynamic = (opcode & 0x0100u) != 0;
            const unsigned op = (opcode >> 6) & 3u;
            return ea(op == 0u ? kBtst : kBchg, dynamic);
        }
        if ((opcode & 0xF9C0u) == 0x08C0u && (opcode & 0x0600u) != 0u) {
            if (mode == 7u && reg == 4u)                              // CAS2
                return (timingImpure040_ = true, s_.sr & sr::kZero) ? misc(56, 6, 49, true)
                                           : misc(51, 6, 44, true);
            return ea(kCas);
        }
        if ((opcode & 0xF9C0u) == 0x00C0u) {                          // CMP2, CHK2
            timingImpure040_ = true;
            return ea((second & 0x0800u) ? kChk2 : kCmp2);
        }
        if ((opcode & 0xFF00u) == 0x0E00u && sizeField != 3u) {       // MOVES
            timingImpure040_ = true;
            if (second & 0x0800u) return ea(kMovesw);
            return ea((second & 0x8000u) ? kMovesa : kMovesd);
        }
        if (mode == 7u && reg == 4u) {                                // to CCR, SR
            const unsigned op = (opcode >> 9) & 7u;
            if (op == 0 || op == 1 || op == 5)
                return sizeField == 0u ? misc(1, 0, 4) : misc(9, 1, 8, true);
        }
        return ea(((opcode >> 9) & 7u) == 6u ? kCmpi : kAlui);
    }

    // --- line 4 ---
    if (line == 4) {
        switch (opcode & 0xFFC0u) {
            case 0x40C0: return ea(kMfsr);
            case 0x42C0: return ea(kMfccr);
            case 0x44C0: return ea(kMtccr);
            case 0x46C0: return ea(kMtsr);
            default: break;
        }
        switch (opcode & 0xFF00u) {
            case 0x4000: case 0x4400: case 0x4600:
                if (sizeField != 3u) return ea(kNeg);
                break;
            case 0x4200:
                if (sizeField != 3u) return ea(kClr);
                break;
            case 0x4A00:
                if (sizeField != 3u) return ea(kAlu);                // TST
                break;
            default: break;
        }
        if ((opcode & 0xFF80u) == 0x4C00u) {                          // MUL.L, DIV.L
            if (opcode & 0x0040u) return ea(kDivl);
            timingImpure040_ = true;
            return ea((second & 0x0800u) ? kMuls : kMulu, true);
        }
        if ((opcode & 0xF140u) == 0x4100u && ((opcode >> 7) & 3u) >= 2u)
            return ea(kChk);
        if ((opcode & 0xF1C0u) == 0x41C0u) return ea(kLea);
        if ((opcode & 0xFFF8u) == 0x4840u) return misc(1, 0, 2);      // SWAP
        if ((opcode & 0xFFC0u) == 0x4840u) return ea(kPea);
        if ((opcode & 0xFFF8u) == 0x4880u) return misc(1, 0, 2);      // EXT.W
        if ((opcode & 0xFFF8u) == 0x48C0u) return misc(1, 0, 1);      // EXT.L
        if ((opcode & 0xFFF8u) == 0x49C0u) return misc(1, 0, 1);      // EXTB
        if ((opcode & 0xFFF8u) == 0x4808u) return misc(3, 2, 1);      // LINK.L
        if ((opcode & 0xFFC0u) == 0x4800u) return ea(kNbcd);
        if ((opcode & 0xFFC0u) == 0x4AC0u && opcode != 0x4AFCu) return ea(kTas);
        if ((opcode & 0xFB80u) == 0x4880u) {                          // MOVEM
            // D' and A' register counts; MOVEM.W adds N - 2 and N
            timingImpure040_ = true;
            unsigned d = 0, a = 0;
            const bool predec = mode == 4u;
            for (unsigned b = 0; b < 16; ++b) {
                if (!(second & (1u << b))) continue;
                const unsigned r = predec ? 15u - b : b;
                if (r < 8u) ++d; else ++a;
            }
            if (d == 0u) d = 1u;
            const bool toRegisters = (opcode & 0x0400u) != 0;
            Timing040 t = ea(toRegisters ? kMovemr : kMovemw);
            t.calc += d + a;
            t.base += d + a;
            if (toRegisters && (opcode & 0x0040u) == 0u && a != 0u) {
                t.calc += a >= 2u ? a - 2u : 0u;
                t.base += a;
            }
            return t;
        }
        if ((opcode & 0xFFC0u) == 0x4EC0u) return ea(kJmp);
        if ((opcode & 0xFFC0u) == 0x4E80u) return ea(kJsr);
        if ((opcode & 0xFFF0u) == 0x4E40u) return misc(16, 0, 16, true);   // TRAP
        if ((opcode & 0xFFF8u) == 0x4E50u) return misc(3, 2, 1);            // LINK
        if ((opcode & 0xFFF8u) == 0x4E58u) return misc(2, 1, 1);            // UNLK
        if ((opcode & 0xFFF8u) == 0x4E60u) return misc(7, 1, 6, true);     // MOVE An,USP
        if ((opcode & 0xFFF8u) == 0x4E68u) return misc(3, 2, 1);            // MOVE USP,An
        switch (opcode) {
            case 0x4E70: return misc(521, 0, 521, true);                    // RESET
            case 0x4E71: return misc(8, 1, 7, true);                        // NOP
            case 0x4E73:                                                     // RTE
                timingImpure040_ = true;
                switch (lastRteFormat_) {
                    case 1: return misc(4, 0, 23, true);
                    case 2: return misc(2, 0, 14, true);
                    case 3: return misc(3, 0, 20, true);
                    case 7: return misc(4, 0, 23, true);
                    default: return misc(2, 0, 13, true);
                }
            case 0x4E74: return misc(6, 1, 5, true);                        // RTD
            case 0x4E75: return misc(5, 0, 5, true);                        // RTS
            case 0x4E76:                                                     // TRAPV
                timingImpure040_ = true;
                return exceptionTaken_ ? misc(19, 0, 19, true) : misc(5, 0, 5, true);
            case 0x4E77: return misc(7, 1, 6, true);                        // RTR
            case 0x4E7A: return misc(11, 1, 10, true);                      // MOVEC Rc,Rn
            case 0x4E7B: return misc(7, 1, 6, true);                        // MOVEC Rn,Rc
            case 0x4AFC: return misc(16, 0, 16, true);                      // ILLEGAL
            default: break;
        }
        return Timing040{};
    }

    // --- line 5 ---
    if (line == 5) {
        if (sizeField == 3u) {
            if (mode == 1u) {                                          // DBcc
                timingImpure040_ = true;
                if (exceptionTaken_) return Timing040{};
                const unsigned condition = (opcode >> 8) & 0xFu;
                if (testCondition(condition)) return misc(4, 0, 4, true);
                return (s_.d[reg] & 0xFFFFu) == 0xFFFFu ? misc(4, 0, 4, true)
                                                        : misc(3, 0, 3, true);
            }
            if (mode == 7u && reg >= 2u)                               // TRAPcc
                return (timingImpure040_ = true, exceptionTaken_) ? misc(19, 0, 19, true) : misc(5, 0, 5, true);
            return ea(kScc);
        }
        return ea(kQuick);
    }

    // --- line 6 ---
    if (line == 6) {
        const unsigned condition = (opcode >> 8) & 0xFu;
        if (condition == 1u) return misc(2, 1, 1);                    // BSR
        if (condition != 0u) timingImpure040_ = true;
        const bool taken = condition == 0u || testCondition(condition);
        return taken ? misc(2, 0, 2) : misc(3, 0, 3);
    }

    // --- lines 8 and c ---
    if (line == 8 || line == 0xC) {
        if (sizeField == 3u) {
            const bool isSigned = (opcode & 0x0100u) != 0;
            if (line == 8) return ea(kDivw);
            return ea(isSigned ? kMuls : kMulu, false);
        }
        if ((opcode & 0x01F0u) == 0x0100u) {                          // ABCD, SBCD
            return (opcode & 0x0008u) ? misc(3, 1, 3) : misc(1, 0, 3);
        }
        if (line == 8 && (opcode & 0x01F0u) == 0x0140u)               // PACK
            return (opcode & 0x0008u) ? misc(3, 2, 3) : misc(1, 0, 3);
        if (line == 8 && (opcode & 0x01F0u) == 0x0180u)               // UNPK
            return (opcode & 0x0008u) ? misc(3, 2, 4) : misc(1, 0, 4);
        if (line == 0xC && (opcode & 0x0130u) == 0x0100u) {           // EXG
            const unsigned opmode = (opcode >> 3) & 0x1Fu;
            if (opmode == 0x09u) return misc(2, 1, 1);
            return misc(1, 0, 1);
        }
        return ea(kAlu);
    }

    // --- lines 9 and d ---
    if (line == 9 || line == 0xD) {
        if (sizeField == 3u) return ea(line == 9 ? kSuba : kAdda);
        if ((opcode & 0x0130u) == 0x0100u)                            // ADDX, SUBX
            return (opcode & 0x0008u) ? misc(3, 1, 2) : misc(1, 0, 1);
        return ea(kAlu);
    }

    // --- line b ---
    if (line == 0xB) {
        if (sizeField == 3u) return ea(kCmpa);
        if ((opcode & 0x0138u) == 0x0108u) return misc(3, 1, 2);      // CMPM
        return ea((opcode & 0x0100u) ? kAlu : kCmp);                  // EOR, CMP
    }

    // --- line e ---
    if (line == 0xE) {
        if ((opcode & 0xF8C0u) == 0xE8C0u) {                          // bit fields
            const unsigned kind = (opcode >> 8) & 7u;
            timingImpure040_ = true;
            const bool registers = (second & 0x0820u) != 0;
            static const Table* const kTables[8] = {
                &kBftst, &kBfext, &kBfchg, &kBfext, &kBfchg, &kBfffo, &kBfchg, &kBfins};
            return ea(*kTables[kind], registers);
        }
        if (sizeField == 3u) {                                        // memory shifts
            const unsigned kind = (opcode >> 9) & 3u;
            const bool left = (opcode & 0x0100u) != 0;
            const Table& t = kind == 0u ? (left ? kAsl : kShift)
                           : kind == 1u ? kShift
                           : kind == 2u ? kRox : kRot;
            return ea(t);
        }
        const unsigned kind = (opcode >> 3) & 3u;
        const bool left = (opcode & 0x0100u) != 0;
        const bool dynamic = (opcode & 0x0020u) != 0;
        const Table& t = kind == 0u ? (left ? kAsl : kShift)
                       : kind == 1u ? kShift
                       : kind == 2u ? kRox : kRot;
        return fromTable040(&t, kRowDn, dynamic, 0);
    }

    // --- line f ---
    if (line == 0xF) {
        // cache pushes, move16 pairs and the fpu: never by opcode alone
        timingImpure040_ = true;
        if ((opcode & 0xFF00u) == 0xF400u) {                          // CINV, CPUSH
            // tables 10-3, 10-4: a dirty line pushes a burst, a clean one 1
            const bool push = (opcode & 0x0020u) != 0;
            const unsigned scope = (opcode >> 3) & 3u;
            constexpr unsigned kLine = 5;
            const unsigned pushed = unsigned(pushes040_ - pushesAtStart040_);
            if (!push) return misc(1, 0, scope == 2u ? 266u : 9u, true);
            if (scope == 1u) return misc(1, 0, 6 + pushed * kLine, true);
            return misc(1, 0, 11 + (256u - pushed) + pushed * kLine, true);
        }
        if ((opcode & 0xFF00u) == 0xF500u) {                          // PFLUSH, PTEST
            if ((opcode & 0xFFD8u) == 0xF548u) return misc(25, 11, 14, true);
            const unsigned opmode = (opcode >> 3) & 3u;
            return opmode == 2u ? misc(27, 1, 26, true) : misc(11, 1, 10, true);
        }
        if ((opcode & 0xFFC0u) == 0xF600u) {                          // MOVE16
            // successive MOVE16s add eight clocks
            Timing040 t;
            if ((opcode & 0xFFF8u) == 0xF620u) t = misc(6, 1, 7, true);
            else switch ((opcode >> 3) & 3u) {
                case 0: t = misc(4, 0, 7, true); break;
                case 1: t = misc(5, 0, 8, true); break;
                default: t = misc(4, 0, 7, true); break;
            }
            if (previousWasMove16_) { t.calc += 8; t.base += 8; }
            return t;
        }
        if (((opcode >> 9) & 7u) != 1u || fpu_ == nullptr) return Timing040{};
        const unsigned type = (opcode >> 6) & 7u;
        Timing040 t;
        switch (type) {
            case 0: {
                const unsigned opclass = second >> 13;
                if (opclass >= 6u) {                                  // FMOVEM data
                    const unsigned listMode = (second >> 11) & 3u;
                    const bool dynamicList = (listMode & 1u) != 0u;
                    unsigned list = dynamicList ? (s_.d[(second >> 4) & 7u] & 0xFFu)
                                                : (second & 0xFFu);
                    unsigned n = 0;
                    for (unsigned b = 0; b < 8; ++b) n += (list >> b) & 1u;
                    t = ea(kFmovem);
                    if (n > 1u) { t.calc += 3 * (n - 1); t.base += 3 * (n - 1); }
                    if (dynamicList) { t.calc += 1; t.base += 1; }
                } else if (opclass >= 4u) {
                    t = ea(kFmctl);
                } else if (opclass == 3u) {
                    const unsigned format = (second >> 10) & 7u;
                    t = format == 1u || format == 5u ? ea(kFmouts)
                      : format == 2u || format == 3u ? ea(kFmoutx) : ea(kFmouti);
                } else if (opclass == 0u) {
                    t = fromTable040(&kFpx, kRowAn, false, 0);        // the FPn row
                } else {
                    switch ((second >> 10) & 7u) {
                        case 0: t = ea(kFpl); break;
                        case 1: t = ea(kFps); break;
                        case 5: t = ea(kFpd); break;
                        case 4: case 6: t = ea(kFpbw); break;
                        default: t = ea(kFpx); break;
                    }
                }
                break;
            }
            case 1:
                if (mode == 1u) {                                     // FDBcc
                    t = fpuConditionTrue040_ ? misc(9, 1, 7) : misc(11, 1, 9);
                } else if (mode == 7u && reg >= 2u) {                 // FTRAPcc
                    t = exceptionTaken_ ? misc(19, 0, 19, true) : misc(6, 1, 5);
                } else {
                    t = ea(kFscc);
                }
                break;
            case 2: case 3:
                // FBcc; FNOP is FBF.W #0, 6 clocks
                t = fpuConditionTrue040_ ? misc(7, 0, 7) : misc(6, 0, 6);
                break;
            case 4:
                t = ea(fpuFrame040_ == 2u ? kFsave2 : fpuFrame040_ == 1u ? kFsave1 : kFsave0);
                break;
            case 5:
                t = ea(fpuFrame040_ == 2u ? kFrest2 : fpuFrame040_ == 1u ? kFrest1 : kFrest0);
                break;
            default:
                return Timing040{};
        }
        t.floatingPoint = true;
        t.fpuHalfClocks = fpuHalfClocks040_;
        return t;
    }
    return Timing040{};
}

void M68000::noteIndexRow040(bool pcBase) {
    if (model_ != Model::Mc68040 || eaRowCount040_ >= 2u) return;
    // the UM 10.6 rows by extension word format
    const uint16_t ext = lastIndexExtension040_;
    unsigned row = kRowIndexBrief;
    if (ext & 0x0100u) {
        const unsigned bdSize = (ext >> 4) & 3u;
        const unsigned indirection = ext & 7u;
        const bool indexSuppressed = (ext & 0x0040u) != 0u;
        if (indirection == 0u) {
            row = bdSize == 1u ? kRowBrXn : kRowBdBrXn;
        } else {
            const bool post = (indirection & 4u) != 0u && !indexSuppressed;
            const bool od = (indirection & 3u) != 1u;
            row = post ? (od ? kRowMemPostOd : kRowMemPost)
                       : (od ? kRowMemPreOd : kRowMemPre);
        }
    }
    eaRows040_[eaRowCount040_] = static_cast<uint8_t>(row);
    eaPc040_[eaRowCount040_] = pcBase;
    ++eaRowCount040_;
}

unsigned M68000::pipeline040Decoded(int outcome) {
    // the same opcode decodes to the same time unless it read more
    constexpr uint8_t kKnown = kMemoKnown040, kValid = kMemoValid040,
                      kInterlocked = kMemoInterlocked040;
    if (!timingMemo040_) timingMemo040_ = std::make_unique<TimingMemo040[]>(0x10000);
    TimingMemo040& memo = timingMemo040_[s_.instructionRegister];
    Timing040 t;
    if (memo.flags & kKnown) {
        t.calc = memo.calc;
        t.lead = memo.lead;
        t.base = memo.base;
        t.valid = (memo.flags & kValid) != 0;
        t.interlocked = (memo.flags & kInterlocked) != 0;
    } else {
        timingImpure040_ = false;
        t = mc68040Timing();
        // a branch read only its outcome; kept by it
        if (outcome >= 0 && t.valid && !t.floatingPoint) {
            TimingMemo040& kept = outcomeMemo040_[size_t(outcome)];
            kept.calc = uint8_t(t.calc);
            kept.lead = uint8_t(t.lead);
            kept.base = uint8_t(t.base);
            kept.flags = uint8_t(kKnown | kValid | (t.interlocked ? kInterlocked : 0));
        }
        // RESET's 521 clocks do not fit: decoded each time
        if (!timingImpure040_ && !t.floatingPoint && t.calc <= 0xFFu &&
            t.lead <= 0xFFu && t.base <= 0xFFu) {
            memo.calc = uint8_t(t.calc);
            memo.lead = uint8_t(t.lead);
            memo.base = uint8_t(t.base);
            memo.flags = uint8_t(kKnown | (t.valid ? kValid : 0) |
                                 (t.interlocked ? kInterlocked : 0));
        }
    }
    previousWasMove16_ = t.valid &&
        (s_.instructionRegister & 0xFFC0u) == 0xF600u;
    if (!t.valid) {
        if (exceptionTaken_) {
            // an untimed exception: TRAP #n's 16 (table 10.5)
            t.valid = true;
            t.calc = 16;
            t.base = 16;
            t.interlocked = true;
        } else {
            // not in the 68040 tables: the 68020's time
            ++untimed040_;
            const unsigned fallback = mc68020CacheCaseCycles();
            t.valid = true;
            t.calc = 1;
            t.base = fallback != 0u ? fallback : 1u;
        }
    }
    // extension words interlock calculate and execute
    if (eaRowCount040_ != 0u) t.interlocked = true;
    // misses add the first bus transfer's two clocks (UM 7.4)
    return pipeline040_.advance(t, 2u * (dataReadMisses_ + instructionFetchCycles_));
}

}  // namespace happymac
