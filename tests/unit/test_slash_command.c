#include "test_util.h"
#include "ui/model/text/slash_command.h"

static bool split_is(const char *text, const char *name, const char *args, bool has_space) {
    SlashCommand c = {0};
    return slash_command_split(str_from_cstr(text), &c) && str_equals(c.name, str_from_cstr(name)) &&
           str_equals(c.args, str_from_cstr(args)) && c.has_space == has_space;
}

static void test_split(void) {
    CHECK(split_is("/deploy prod --now", "deploy", "prod --now", true));
    CHECK(split_is("/deploy   two\nlines ", "deploy", "two\nlines ", true));
    CHECK(split_is("/poll", "poll", "", false));
    CHECK(split_is("/poll ", "poll", "", true));
    CHECK(split_is("/", "", "", false));
    CHECK(split_is("/usr/bin/env x", "usr/bin/env", "x", true));
}

static void test_not_a_command(void) {
    SlashCommand c = {0};
    CHECK(!slash_command_split(str_from_cstr(""), &c));
    CHECK(!slash_command_split(str_from_cstr("hi /poll"), &c));
    CHECK(!slash_command_split(str_from_cstr(" /poll"), &c));
    CHECK(!slash_command_split((StrSlice){0}, &c));
    CHECK(!slash_command_split(str_from_cstr("/poll"), NULL));
}

int main(void) {
    RUN_TEST(test_split);
    RUN_TEST(test_not_a_command);
    return test_finish("slash_command");
}
