// Focused tests of the areas the final presenter blacks out: True Ultrawide's sides during a fade and the rows True Aspect
// Ratio leaves empty.
#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "dcp_ultrawide_sides.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);          \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

using namespace DcpUltrawide;

void TestSides() {
    const SideAreas wide = SidesOf({2520, 1080});
    CHECK(wide.left.left == 0 && wide.left.right == 300 && wide.right.left == 2220 && wide.right.right == 2520);
    CHECK(wide.left.top == 0 && wide.left.bottom == 1080 && wide.right.bottom == 1080);
    const SideAreas super = SidesOf({3840, 1080});
    CHECK(super.left.right == 960 && super.right.left == 2880);
    CHECK(SidesOf({1920, 1080}).left.Empty() && SidesOf({1920, 1080}).right.Empty());
    CHECK(SidesOf({1440, 1080}).left.Empty());
    CHECK(SidesOf({1921, 1080}).left.Empty()); // one pixel of rounding slack is not a side area
    CHECK(SidesOf({}).left.Empty());
}

void TestHiddenRows() {
    RowAreas rows = HiddenRows({1280, 960}, {});
    CHECK(rows.above.Empty() && rows.below.Empty());
    rows = HiddenRows({1280, 960}, {0.125f, 0.875f});
    CHECK(rows.above.top == 0 && rows.above.bottom == 120 && rows.above.left == 0 && rows.above.right == 1280);
    CHECK(rows.below.top == 840 && rows.below.bottom == 960 && rows.below.right == 1280);
    rows = HiddenRows({1280, 800}, {0.0f, 0.95f});
    CHECK(rows.above.Empty() && rows.below.top == 760 && rows.below.bottom == 800);
    rows = HiddenRows({1280, 1024}, {-0.5f, 1.5f});
    CHECK(rows.above.Empty() && rows.below.Empty());
    // Rows that make no sense hide nothing.
    for (const Rows bad : {Rows{0.9f, 0.1f}, Rows{0.5f, 0.5f}, Rows{std::nanf(""), std::nanf("")}}) {
        rows = HiddenRows({1280, 960}, bad);
        CHECK(rows.above.Empty() && rows.below.Empty());
    }
    rows = HiddenRows({}, {0.1f, 0.9f});
    CHECK(rows.above.Empty() && rows.below.Empty());
}

} // namespace

int main() {
    TestSides();
    TestHiddenRows();
    if (g_failures) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ultrawide sides tests passed\n");
    return 0;
}
