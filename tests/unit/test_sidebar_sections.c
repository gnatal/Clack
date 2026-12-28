#include <stdlib.h>
#include <string.h>

#include "test_util.h"
#include "ui/model/navigation/sidebar_sections.h"

static SidebarLayout g_layout;

static void test_sections_lifecycle(void) {
    sidebar_init(&g_layout);
    uint32_t work = 0;
    uint32_t fun = 0;
    CHECK(sidebar_section_create(&g_layout, str_from_cstr("Work"), &work) == ERR_OK && work != 0);
    CHECK(sidebar_section_create(&g_layout, str_from_cstr("Fun"), &fun) == ERR_OK && fun != work);
    CHECK(sidebar_section_create(&g_layout, str_from_cstr(""), &fun) == ERR_INVALID_ARG);
    CHECK(sidebar_section_create(&g_layout, str_from_cstr("bad\nname"), &fun) != ERR_OK);
    CHECK(sidebar_section_rename(&g_layout, work, str_from_cstr("Projects")) == ERR_OK);
    CHECK(strcmp(g_layout.sections[0].name, "Projects") == 0);
    CHECK(sidebar_section_move(&g_layout, fun, -1) == ERR_OK && g_layout.sections[0].id == fun);
    g_layout.sections[0].is_collapsed = true;

    CHECK(sidebar_assign(&g_layout, 100, work) == ERR_OK && sidebar_section_of(&g_layout, 100) == work);
    CHECK(sidebar_assign(&g_layout, 100, 999) != ERR_OK);
    CHECK(sidebar_section_delete(&g_layout, work) == ERR_OK);
    CHECK(sidebar_section_of(&g_layout, 100) == 0);

    CHECK(sidebar_set_starred(&g_layout, 7, true) == ERR_OK && sidebar_is_starred(&g_layout, 7));
    CHECK(sidebar_set_starred(&g_layout, 7, true) == ERR_OK && g_layout.starred_count == 1);
    sidebar_forget_channel(&g_layout, 7);
    CHECK(!sidebar_is_starred(&g_layout, 7));

    uint32_t id = 0;
    while (g_layout.section_count < SIDEBAR_MAX_SECTIONS) {
        CHECK(sidebar_section_create(&g_layout, str_from_cstr("x"), &id) == ERR_OK);
    }
    CHECK(sidebar_section_create(&g_layout, str_from_cstr("one too many"), &id) == ERR_LIMIT_REACHED);
}

static void test_codec_roundtrip_and_rejects(void) {
    sidebar_init(&g_layout);
    uint32_t a = 0;
    CHECK(sidebar_section_create(&g_layout, str_from_cstr("Clients \xC3\xA9"), &a) == ERR_OK);
    CHECK(sidebar_assign(&g_layout, 11, a) == ERR_OK && sidebar_set_starred(&g_layout, 12, true) == ERR_OK);
    g_layout.is_unreads_only = true;
    g_layout.sort = SIDEBAR_SORT_RECENT;
    g_layout.is_dms_collapsed = true;
    static uint8_t blob[SIDEBAR_MAX_PLAIN_BYTES];
    size_t len = 0;
    CHECK(sidebar_encode(&g_layout, blob, sizeof(blob), &len) == ERR_OK);
    SidebarLayout back;
    CHECK(sidebar_decode(bytes_make(blob, len), &back) == ERR_OK);
    CHECK(back.section_count == 1 && back.sections[0].id == a && strcmp(back.sections[0].name, "Clients \xC3\xA9") == 0);
    CHECK(sidebar_section_of(&back, 11) == a && sidebar_is_starred(&back, 12));
    CHECK(back.is_unreads_only && back.sort == SIDEBAR_SORT_RECENT && back.is_dms_collapsed &&
          !back.is_channels_collapsed);

    SidebarLayout untouched;
    sidebar_init(&untouched);
    SidebarLayout target = untouched;
    for (size_t cut = 0; cut < len; cut++) {
        CHECK(sidebar_decode(bytes_make(blob, cut), &target) != ERR_OK);
    }
    static uint8_t bad[SIDEBAR_MAX_PLAIN_BYTES + 1];
    memcpy(bad, blob, len);
    bad[len] = 0;
    CHECK(sidebar_decode(bytes_make(bad, len + 1u), &target) != ERR_OK);
    memcpy(bad, blob, len);
    bad[0] = 2;
    CHECK(sidebar_decode(bytes_make(bad, len), &target) != ERR_OK);
    memcpy(bad, blob, len);
    bad[2] = 7;
    CHECK(sidebar_decode(bytes_make(bad, len), &target) != ERR_OK);
    CHECK(memcmp(&target, &untouched, sizeof(target)) == 0);
    srand(16);
    for (int i = 0; i < 4000; i++) {
        size_t n = (size_t)(rand() % 80);
        for (size_t k = 0; k < n; k++) {
            bad[k] = (uint8_t)rand();
        }
        (void)sidebar_decode(bytes_make(bad, n), &target);
    }
}

static const SidebarGroup *find_group(const SidebarView *view, SidebarGroupKind kind) {
    for (uint32_t i = 0; i < view->group_count; i++) {
        if (view->groups[i].kind == kind) {
            return &view->groups[i];
        }
    }
    return NULL;
}

static void test_view_groups_filters_and_sorts(void) {
    sidebar_init(&g_layout);
    uint32_t work = 0;
    uint32_t empty = 0;
    CHECK(sidebar_section_create(&g_layout, str_from_cstr("Work"), &work) == ERR_OK);
    CHECK(sidebar_section_create(&g_layout, str_from_cstr("Empty"), &empty) == ERR_OK);
    SidebarChannelInfo infos[] = {
        {.id = 1, .label = str_from_cstr("general"), .last_activity_ms = 50},
        {.id = 2, .label = str_from_cstr("Backend"), .has_unread = true, .last_activity_ms = 10},
        {.id = 3, .label = str_from_cstr("ana"), .is_direct = true, .last_activity_ms = 90},
        {.id = 4, .label = str_from_cstr("random"), .last_activity_ms = 70},
    };
    CHECK(sidebar_assign(&g_layout, 2, work) == ERR_OK);
    CHECK(sidebar_set_starred(&g_layout, 4, true) == ERR_OK);
    SidebarView view;
    sidebar_build_view(&g_layout, infos, 4, &view);
    CHECK(view.group_count == 5);
    CHECK(view.groups[0].kind == SIDEBAR_GROUP_STARRED && view.groups[0].count == 1 &&
          view.rows[view.groups[0].first] == 3);
    CHECK(view.groups[1].kind == SIDEBAR_GROUP_SECTION && view.groups[1].section_id == work &&
          view.groups[1].count == 1);
    CHECK(view.groups[2].kind == SIDEBAR_GROUP_SECTION && view.groups[2].count == 0);
    const SidebarGroup *channels = find_group(&view, SIDEBAR_GROUP_CHANNELS);
    const SidebarGroup *direct = find_group(&view, SIDEBAR_GROUP_DIRECT);
    CHECK(channels != NULL && channels->count == 1 && view.rows[channels->first] == 0);
    CHECK(direct != NULL && direct->count == 1 && view.rows[direct->first] == 2);

    g_layout.is_unreads_only = true;
    infos[2].is_active = true;
    sidebar_build_view(&g_layout, infos, 4, &view);
    CHECK(find_group(&view, SIDEBAR_GROUP_CHANNELS) == NULL);
    direct = find_group(&view, SIDEBAR_GROUP_DIRECT);
    CHECK(direct != NULL && direct->count == 1);
    CHECK(find_group(&view, SIDEBAR_GROUP_STARRED) == NULL);
    CHECK(view.groups[0].kind == SIDEBAR_GROUP_SECTION && view.groups[0].section_id == work &&
          view.groups[0].count == 1);

    sidebar_init(&g_layout);
    SidebarChannelInfo plain[] = {
        {.id = 1, .label = str_from_cstr("zeta"), .last_activity_ms = 1},
        {.id = 2, .label = str_from_cstr("Alpha"), .last_activity_ms = 2},
        {.id = 3, .label = str_from_cstr("mid"), .last_activity_ms = 3},
    };
    sidebar_build_view(&g_layout, plain, 3, &view);
    channels = find_group(&view, SIDEBAR_GROUP_CHANNELS);
    CHECK(channels != NULL && channels->count == 3 && view.rows[channels->first] == 1 &&
          view.rows[channels->first + 2u] == 0);
    g_layout.sort = SIDEBAR_SORT_RECENT;
    sidebar_build_view(&g_layout, plain, 3, &view);
    channels = find_group(&view, SIDEBAR_GROUP_CHANNELS);
    CHECK(channels != NULL && view.rows[channels->first] == 2 && view.rows[channels->first + 2u] == 0);
}

static void test_reorder_seed_and_group_moves(void) {
    sidebar_init(&g_layout);
    uint32_t work = 0;
    CHECK(sidebar_section_create(&g_layout, str_from_cstr("Work"), &work) == ERR_OK);
    SidebarChannelInfo infos[] = {
        {.id = 10, .label = str_from_cstr("alpha")},
        {.id = 20, .label = str_from_cstr("beta"), .has_unread = true},
        {.id = 30, .label = str_from_cstr("gamma")},
        {.id = 40, .label = str_from_cstr("delta"), .has_unread = true},
        {.id = 50, .label = str_from_cstr("alice"), .is_direct = true},
    };
    g_layout.is_unreads_only = true;
    sidebar_seed_custom_order(&g_layout, infos, 5);
    CHECK(g_layout.custom_order_count == 5u);
    CHECK(g_layout.custom_order[0] == 10u && g_layout.custom_order[1] == 20u &&
          g_layout.custom_order[2] == 40u && g_layout.custom_order[3] == 30u &&
          g_layout.custom_order[4] == 50u);
    g_layout.is_unreads_only = false;

    CHECK(sidebar_channel_reorder(&g_layout, 30u, 20u) == ERR_OK);
    CHECK(g_layout.sort == SIDEBAR_SORT_CUSTOM);
    SidebarView view;
    sidebar_build_view(&g_layout, infos, 5, &view);
    const SidebarGroup *channels = find_group(&view, SIDEBAR_GROUP_CHANNELS);
    CHECK(channels != NULL && channels->count == 4u);
    CHECK(infos[view.rows[channels->first + 0u]].id == 10u);
    CHECK(infos[view.rows[channels->first + 1u]].id == 30u);
    CHECK(infos[view.rows[channels->first + 2u]].id == 20u);
    CHECK(infos[view.rows[channels->first + 3u]].id == 40u);

    CHECK(sidebar_channel_reorder_after(&g_layout, 10u, 40u) == ERR_OK);
    sidebar_build_view(&g_layout, infos, 5, &view);
    channels = find_group(&view, SIDEBAR_GROUP_CHANNELS);
    CHECK(channels != NULL && channels->count == 4u);
    CHECK(infos[view.rows[channels->first + 0u]].id == 30u);
    CHECK(infos[view.rows[channels->first + 1u]].id == 20u);
    CHECK(infos[view.rows[channels->first + 2u]].id == 40u);
    CHECK(infos[view.rows[channels->first + 3u]].id == 10u);

    CHECK(sidebar_group_accepts_channel(SIDEBAR_GROUP_STARRED, false));
    CHECK(sidebar_group_accepts_channel(SIDEBAR_GROUP_STARRED, true));
    CHECK(sidebar_group_accepts_channel(SIDEBAR_GROUP_SECTION, false));
    CHECK(sidebar_group_accepts_channel(SIDEBAR_GROUP_SECTION, true));
    CHECK(sidebar_group_accepts_channel(SIDEBAR_GROUP_CHANNELS, false));
    CHECK(!sidebar_group_accepts_channel(SIDEBAR_GROUP_CHANNELS, true));
    CHECK(!sidebar_group_accepts_channel(SIDEBAR_GROUP_DIRECT, false));
    CHECK(sidebar_group_accepts_channel(SIDEBAR_GROUP_DIRECT, true));

    CHECK(sidebar_channel_move_to_group(&g_layout, 20u, SIDEBAR_GROUP_SECTION, work) == ERR_OK);
    CHECK(sidebar_section_of(&g_layout, 20u) == work && !sidebar_is_starred(&g_layout, 20u));
    CHECK(sidebar_channel_move_to_group(&g_layout, 20u, SIDEBAR_GROUP_STARRED, 0u) == ERR_OK);
    CHECK(sidebar_is_starred(&g_layout, 20u));
    CHECK(sidebar_channel_reorder(&g_layout, 30u, 20u) == ERR_OK);
    CHECK(sidebar_is_starred(&g_layout, 30u) && sidebar_section_of(&g_layout, 30u) == 0u);
    CHECK(sidebar_channel_move_to_group(&g_layout, 30u, SIDEBAR_GROUP_CHANNELS, 0u) == ERR_OK);
    CHECK(!sidebar_is_starred(&g_layout, 30u) && sidebar_section_of(&g_layout, 30u) == 0u);
    CHECK(sidebar_channel_move_to_group(&g_layout, 30u, SIDEBAR_GROUP_SECTION, 0u) == ERR_INVALID_ARG);
    CHECK(sidebar_channel_move_to_group(&g_layout, 30u, SIDEBAR_GROUP_SECTION, 999u) == ERR_INVALID_ARG);

    static uint8_t blob[SIDEBAR_MAX_PLAIN_BYTES];
    size_t len = 0;
    CHECK(sidebar_encode(&g_layout, blob, sizeof(blob), &len) == ERR_OK);
    SidebarLayout back;
    CHECK(sidebar_decode(bytes_make(blob, len), &back) == ERR_OK);
    CHECK(back.sort == SIDEBAR_SORT_CUSTOM && back.custom_order_count == g_layout.custom_order_count);
    CHECK(memcmp(back.custom_order, g_layout.custom_order, back.custom_order_count * sizeof(uint64_t)) == 0);

    CHECK(len >= 16u);
    memcpy(&blob[len - 8u], &blob[len - 16u], 8u);
    CHECK(sidebar_decode(bytes_make(blob, len), &back) != ERR_OK);

    sidebar_init(&g_layout);
    for (uint64_t i = 1; i <= SIDEBAR_MAX_STARRED; i++) {
        CHECK(sidebar_set_starred(&g_layout, i, true) == ERR_OK);
    }
    CHECK(sidebar_channel_reorder(&g_layout, 500u, 1u) == ERR_LIMIT_REACHED);
    CHECK(g_layout.sort == SIDEBAR_SORT_ALPHA && g_layout.custom_order_count == 0u);
}

int main(void) {
    RUN_TEST(test_sections_lifecycle);
    RUN_TEST(test_codec_roundtrip_and_rejects);
    RUN_TEST(test_view_groups_filters_and_sorts);
    RUN_TEST(test_reorder_seed_and_group_moves);
    return test_finish("sidebar_sections");
}
