// Part 20 unit test: CalDAV URL SSRF validation and XML/ICS <multistatus> parsing.

#include <stdio.h>
#include <string.h>

#include "net/caldav.h"
#include "test_util.h"

static void test_caldav_url_validation(void) {
    char host[256] = {0};
    char path[512] = {0};
    uint16_t port = 0;

    CHECK(caldav_validate_url(str_from_cstr("https://cal.example.com/dav/team/"), host, &port, path) == ERR_OK);
    CHECK(strcmp(host, "cal.example.com") == 0);
    CHECK(port == 443u);
    CHECK(strcmp(path, "/dav/team/") == 0);

    CHECK(caldav_validate_url(str_from_cstr("https://cal.example.com:8443/cal"), host, &port, path) == ERR_OK);
    CHECK(port == 8443u);
    CHECK(strcmp(path, "/cal") == 0);

    // Reject plaintext HTTP, embedded credentials, localhost/loopback, and control chars.
    CHECK(caldav_validate_url(str_from_cstr("http://cal.example.com/dav/"), host, &port, path) == ERR_FORBIDDEN);
    CHECK(caldav_validate_url(str_from_cstr("https://user:pass@cal.example.com/dav/"), host, &port, path) ==
          ERR_FORBIDDEN);
    CHECK(caldav_validate_url(str_from_cstr("https://localhost/dav/"), host, &port, path) == ERR_FORBIDDEN);
    CHECK(caldav_validate_url(str_from_cstr("https://127.0.0.1/dav/"), host, &port, path) == ERR_FORBIDDEN);
    CHECK(caldav_validate_url(str_from_cstr("https://cal.example.com/bad\r\npath"), host, &port, path) ==
          ERR_INVALID_ARG);
}

static void test_caldav_multistatus_parse(void) {
    static const char xml[] =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<D:multistatus xmlns:D=\"DAV:\" xmlns:C=\"urn:ietf:params:xml:ns:caldav\">\n"
        "  <D:response>\n"
        "    <D:propstat><D:prop>\n"
        "      <C:calendar-data>BEGIN:VCALENDAR\r\n"
        "BEGIN:VEVENT\r\n"
        "SUMMARY:Afternoon Design &amp; Review\r\n"
        "DTSTART:20261215T160000Z\r\n"
        "DTEND:20261215T170000Z\r\n"
        "LOCATION:https://meet.google.com/abc-defg-hij\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR</C:calendar-data>\n"
        "    </D:prop></D:propstat>\n"
        "  </D:response>\n"
        "  <D:response>\n"
        "    <D:propstat><D:prop>\n"
        "      <calendar-data><![CDATA[BEGIN:VCALENDAR\r\n"
        "BEGIN:VEVENT\r\n"
        "SUMMARY:Morning Standup\r\n"
        "DTSTART:20261215T090000Z\r\n"
        "DTEND:20261215T093000Z\r\n"
        "LOCATION:clack://huddle/general\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR]]></calendar-data>\n"
        "    </D:prop></D:propstat>\n"
        "  </D:response>\n"
        "</D:multistatus>\n";

    CalendarSchedule sched = {0};
    CHECK(caldav_parse_multistatus(str_from_cstr(xml), &sched) == ERR_OK);
    CHECK(sched.count == 2u);
    // Must be sorted chronologically: Morning Standup (09:00) before Afternoon Design & Review (16:00).
    CHECK(strcmp(sched.events[0].summary, "Morning Standup") == 0);
    CHECK(sched.events[0].has_meeting_url);
    CHECK(strcmp(sched.events[0].meeting_url, "clack://huddle/general") == 0);
    CHECK(strcmp(sched.events[1].summary, "Afternoon Design & Review") == 0);
    CHECK(sched.events[1].has_meeting_url);
    CHECK(strcmp(sched.events[1].meeting_url, "https://meet.google.com/abc-defg-hij") == 0);
    CHECK(sched.events[0].start_unix_s < sched.events[1].start_unix_s);
}

int main(void) {
    RUN_TEST(test_caldav_url_validation);
    RUN_TEST(test_caldav_multistatus_parse);
    return test_finish("test_caldav");
}
