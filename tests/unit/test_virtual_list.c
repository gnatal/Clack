#include "test_util.h"
#include "ui/virtual_list.h"

static void test_range_covers_viewport_only(void) {
    float h[100];
    for (int i = 0; i < 100; i++) {
        h[i] = 20.0f;
    }
    // Viewport 100 px at scroll 400: rows 20..24 are visible.
    VirtualRange r = virtual_list_range(h, 100, 400.0f, 100.0f, 0.0f);
    CHECK(r.first == 20 && r.end == 25);
    CHECK(r.top_pad == 400.0f && r.bottom_pad == 1500.0f && r.total == 2000.0f);
    // Overscan adds rows on both sides.
    r = virtual_list_range(h, 100, 400.0f, 100.0f, 40.0f);
    CHECK(r.first == 18 && r.end == 27);
    CHECK(r.top_pad + r.bottom_pad + 20.0f * (float)(r.end - r.first) == r.total);
}

static void test_range_edges(void) {
    float h[3] = {10.0f, 50.0f, 10.0f};
    VirtualRange r = virtual_list_range(h, 3, 0.0f, 1000.0f, 0.0f);  // Everything fits.
    CHECK(r.first == 0 && r.end == 3 && r.bottom_pad == 0.0f && r.total == 70.0f);
    r = virtual_list_range(h, 3, 15.0f, 5.0f, 0.0f);  // Inside the tall middle row.
    CHECK(r.first == 1 && r.end == 2 && r.top_pad == 10.0f);
    r = virtual_list_range(h, 0, 0.0f, 100.0f, 0.0f);
    CHECK(r.first == 0 && r.end == 0 && r.total == 0.0f);
}

static void test_fifty_thousand_rows_lays_out_a_handful(void) {
    static float h[50000];
    for (int i = 0; i < 50000; i++) {
        h[i] = (i % 3 == 0) ? 44.0f : 22.0f;
    }
    VirtualRange r = virtual_list_range(h, 50000, 600000.0f, 800.0f, 200.0f);
    CHECK(r.end - r.first < 80);  // Layout cost depends on the viewport, not the count.
}

static void test_offsets_and_index_lookup(void) {
    float h[4] = {10.0f, 20.0f, 30.0f, 40.0f};
    CHECK(virtual_list_offset_of(h, 4, 0) == 0.0f);
    CHECK(virtual_list_offset_of(h, 4, 2) == 30.0f);
    CHECK(virtual_list_offset_of(h, 4, 4) == 100.0f);
    float top = -1.0f;
    CHECK(virtual_list_index_at(h, 4, 35.0f, &top) == 2 && top == 30.0f);
    CHECK(virtual_list_index_at(h, 4, 0.0f, &top) == 0 && top == 0.0f);
    CHECK(virtual_list_index_at(h, 4, 999.0f, &top) == 3 && top == 60.0f);  // Clamped.
}

int main(void) {
    RUN_TEST(test_range_covers_viewport_only);
    RUN_TEST(test_range_edges);
    RUN_TEST(test_fifty_thousand_rows_lays_out_a_handful);
    RUN_TEST(test_offsets_and_index_lookup);
    return test_finish("virtual_list");
}
