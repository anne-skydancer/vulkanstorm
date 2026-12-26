// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
// The first part is ported from the tests of Aurora Viewer's app/worn_complete.rs as of 2026-12-22 (PR 5497, Rohacan
// Hirons and the Aurora Viewer contributors, GPL-3.0-or-later).
#include "../../indra/newview/llworncomplete.h"
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
using Id = std::uint64_t;
using Regions = std::vector<std::uint64_t>;
using llworncomplete::Change;
using Person = llworncomplete::Person<Id>;
using Completion = llworncomplete::Completion<Id>;
using Log = std::vector<std::pair<int, Change>>;

void check(bool valid, const std::string& why)
{
    if (!valid) throw std::runtime_error(why);
}

Person person(Id id, std::uint64_t region, int first, int last)
{
    Person person{ id, region, {} };
    for (int i = first; i < last; ++i) person.missing.push_back(id * 1000 + i);
    return person;
}

std::optional<Change> look(Completion& c, const std::vector<Person>& around, std::size_t prims, std::size_t objects, double now,
                           bool everything = false)
{
    return c.look(around, [](Id) { return true; }, [&](Id) { return prims; }, [&](const Regions&) { return objects; }, everything, now);
}

// a look every second, the world unchanged and the region silent
Log looks(Completion& c, const std::vector<Person>& around, std::size_t prims, double& t, int seconds)
{
    Log log;
    for (int s = 1; s <= seconds; ++s)
    {
        t += 1;
        if (const auto change = look(c, around, prims, 1000, t)) log.emplace_back(s, *change);
    }
    return log;
}

constexpr Change started(std::size_t people, std::size_t missing) { return { Change::STARTED, people, missing, 0 }; }
constexpr Change ended(std::size_t people, std::size_t missing, std::size_t prims) { return { Change::ENDED, people, missing, prims }; }

void nothing_is_asked_while_objects_come_or_nothing_is_missing()
{
    Completion c; double t = 100;
    check(looks(c, { person(1, 7, 0, 0) }, 4, t, 120).empty(), "asked for someone complete");
    for (int left = 39; left > 0; --left)
        check(looks(c, { person(1, 7, 0, left) }, 4, t, 5).empty(), "asked while one comes every 5 s");
    check(c.regions().empty(), "a region is asked");
}

void someone_stuck_has_their_region_asked_until_their_prims_stop_coming()
{
    Completion c; double t = 100;
    const std::vector<Person> all{ person(1, 7, 0, 3), person(2, 9, 0, 0) };
    check(looks(c, all, 1, t, 11) == Log{ { 11, started(1, 3) } }, "not asked after 10 s");
    check(c.regions() == Regions{ 7 }, "the region of the complete one is not left alone");
    check(looks(c, all, 1, t, 12).empty(), "ended while missing");
    const std::vector<Person> whole{ person(1, 7, 0, 0), person(2, 9, 0, 0) };
    for (int prims = 0; prims < 10; ++prims)
        check(looks(c, whole, 3 + prims * 20, t, 1).empty(), "ended while linked prims come");
    check(looks(c, whole, 183, t, 10) == Log{ { 5, ended(1, 0, 183) } }, "not ended 5 s after the last prim");
    check(c.regions().empty(), "a region is still asked");
    check(looks(c, whole, 183, t, 600).empty(), "asked again for nothing");
}

void what_did_not_come_is_asked_for_four_times_at_most()
{
    Completion c; double t = 100;
    const std::vector<Person> stale{ person(1, 7, 0, 2) };
    const Log expected{ { 11, started(1, 2) }, { 56, ended(1, 2, 4) }, { 96, started(1, 2) }, { 141, ended(1, 2, 4) },
                        { 181, started(1, 2) }, { 226, ended(1, 2, 4) }, { 476, started(1, 2) }, { 521, ended(1, 2, 4) } };
    check(looks(c, stale, 4, t, 3600) == expected, "not 30 s twice, then 4 minutes apart");
    // they put on two more that do not come: those two, once
    const Log more = looks(c, { person(1, 7, 0, 4) }, 4, t, 600);
    check(more.size() == 2 && more[0] == std::pair{ 11, started(1, 2) }, "the new ones are not asked for once");
    // gone, then back: asked again
    check(!c.look({}, [](Id) { return false; }, [](Id) { return 0; }, [](const Regions&) { return 0; }, false, t), "a change from nobody");
    check(looks(c, stale, 4, t, 20).size() == 1, "not asked again once back");
}

void a_region_slow_to_answer_is_waited_for()
{
    Completion c; double t = 100;
    const std::vector<Person> all{ person(1, 7, 0, 20) };
    looks(c, all, 4, t, 11);
    for (int s = 0; s < 40; ++s)
        check(!look(c, all, 4, 1000 + s / 5, ++t), "given up after " + std::to_string(s) + " s");
    int over = 0;
    for (int s = 1; s <= 30 && !over; ++s)
        if (look(c, all, 4, 1010 + std::min(s, 10) * 80, ++t)) over = s;
    check(over == 25, "not ended 15 s after the last objects");
}

void someone_is_awaited_until_given_up()
{
    const std::vector<Person> all{ person(1, 7, 0, 2), person(2, 7, 0, 0) };
    {
        Completion c; double t = 100;
        int shown = 0;
        for (int s = 1; s <= 600 && !shown; ++s)
        {
            looks(c, all, 4, t, 1);
            const auto awaited = c.awaited(all, t);
            check(!awaited.contains(2), "the complete one is awaited");
            if (awaited.empty()) shown = s;
        }
        check(shown == 226, "not given up with the third request");
    }
    Completion c; const double t = 100;
    check(c.awaited(all, t).size() == 1 && c.awaited(all, t + 299).size() == 1, "given up before 5 minutes");
    check(c.awaited(all, t + 300).empty(), "awaited after 5 minutes");
    c.awaited({}, t + 300);
    check(c.awaited(all, t + 301).size() == 1, "something else missing does not count from there");
}

void one_that_arrives_meanwhile_is_completed_as_well()
{
    Completion c; double t = 100;
    looks(c, { person(1, 7, 0, 2) }, 4, t, 11);
    looks(c, { person(1, 7, 0, 2), person(2, 7, 0, 9) }, 4, t, 5);
    check(looks(c, { person(2, 7, 0, 9) }, 4, t, 10).empty(), "ended with the first one");
    check(c.regions() == Regions{ 7 }, "the region is not asked any more");
}

void a_region_that_still_sends_is_not_cut_off()
{
    const std::vector<Person> all{ person(1, 7, 0, 20), person(2, 7, 0, 20) };
    {
        Completion c; double t = 100;
        looks(c, all, 4, t, 11);
        for (int s = 0; s < 120; ++s)
            check(!look(c, all, 4, 1000 + s * 100, ++t), "cut off after " + std::to_string(s) + " s");
        int over = 0;
        for (int s = 1; s <= 20 && !over; ++s)
            if (look(c, all, 4, 12900 + s, ++t)) over = s;
        check(over == 15, "nearly nothing more is not quiet");
    }
    Completion c; double t = 100;
    looks(c, all, 4, t, 11);
    int over = 0;
    for (int s = 1; s <= 400 && !over; ++s)
        if (look(c, all, 4, 1000 + s * 100, ++t)) over = s;
    check(over == 300, "a region never quiet is not ended after 5 minutes");
}

void a_silent_region_is_not_waited_for_because_people_come_and_go()
{
    Completion c; double t = 100;
    const std::vector<Person> all{ person(1, 7, 0, 20) };
    looks(c, all, 4, t, 11);
    int over = 0;
    for (int s = 1; s <= 60 && !over; ++s)
        if (look(c, all, 4 + s % 3, 1000 + std::min(s, 5) * 100, ++t)) over = s;
    check(over == 20, "kept open for nothing");
}

void a_reload_does_not_end_while_others_are_being_sent()
{
    Completion c; double t = 100;
    c.reload(1, 7, t);
    for (int s = 0; s < 60; ++s)
        check(!look(c, { person(1, 7, 0, 0), person(2, 7, 0, 20) }, 4, 1000 + s * 100, ++t), "ended after " + std::to_string(s) + " s");
    check(look(c, { person(1, 7, 0, 0), person(2, 7, 0, 0) }, 4, 7000, ++t).has_value(), "not ended once all came");
}

void those_arriving_are_waited_for_a_while()
{
    Completion c; double t = 100;
    std::optional<std::pair<int, Change>> first;
    for (int s = 0; s < 60 && !first; ++s)
        if (const Log log = looks(c, { person(1, 7, 0, 5), person(2, 8, 0, 100 - s) }, 4, t, 1); !log.empty())
            first = { s, log.back().second };
    check(first == std::pair{ 25, started(2, 5 + 75) }, "not asked after 25 s");
    check(c.regions() == Regions{ 7, 8 }, "not both regions");
}

void requests_rest_and_leave_the_windows_theirs()
{
    const std::vector<Person> other{ person(2, 7, 0, 1) };
    {
        Completion c; double t = 100;
        looks(c, { person(1, 7, 0, 1) }, 4, t, 11);
        check(!c.regions().empty(), "no request");
        looks(c, { person(1, 7, 0, 0) }, 4, t, 6);
        check(c.regions().empty(), "still a request");
        check(looks(c, other, 4, t, 29).empty(), "no rest");
        check(looks(c, other, 4, t, 1).size() == 1, "no request after the rest");
    }
    Completion c;
    for (int s = 0; s < 60; ++s)
        check(!look(c, other, 4, 0, 100 + s, true), "asked while Area Search asks already");
}

void a_request_ends_when_its_people_leave()
{
    Completion c; double t = 100;
    looks(c, { person(1, 7, 0, 1) }, 4, t, 11);
    check(looks(c, {}, 0, t, 1).size() == 1, "not ended");
    check(c.regions().empty(), "still asked");
}

void someone_reset_is_asked_for_whatever_is_missing()
{
    Completion c; double t = 100;
    const std::vector<Person> all{ person(1, 7, 0, 0), person(2, 9, 0, 0) };
    check(looks(c, all, 1, t, 60).empty(), "asked for nothing");
    c.reload(1, 7, t);
    check(c.regions() == Regions{ 7 }, "not asked");
    check(looks(c, all, 17, t, 10).empty(), "ended early");
    c.reload(2, 9, t);
    check(c.regions() == Regions{ 7, 9 }, "not both");
    check(looks(c, all, 17, t, 19).empty(), "the wait does not start again");
    check(looks(c, all, 17, t, 1).size() == 1, "not ended after 20 s");
    // what had been given up is asked for again: awaited once more
    Completion d; t = 100;
    const std::vector<Person> stale{ person(1, 7, 0, 2) };
    looks(d, stale, 4, t, 226);
    check(d.awaited(stale, t).empty(), "not given up");
    d.reload(1, 7, t);
    check(d.awaited(stale, t).size() == 1, "still given up after a reset");
}

// ListedWait: the seconds someone stays a cloud
int cloud(int listed, bool appeared, const std::function<int(int)>& worn, const std::function<bool(int)>& awaited)
{
    llworncomplete::ListedWait wait;
    for (int s = 0; s < 1000; ++s)
        if (!wait.waiting(worn(s), listed, appeared, awaited(s), 100. + s)) return s;
    return 1000;
}

void the_cloud()
{
    const auto never = [](int) { return false; };
    const auto until = [](int end) { return [=](int s) { return s < end; }; };
    const auto wears = [](int count) { return [=](int) { return count; }; };
    check(cloud(20, true, wears(20), never) == 0, "someone complete waits");
    check(cloud(20, true, [](int s) { return s; }, until(1000)) == 20, "shown before or after the last piece");
    check(cloud(20, true, wears(19), until(1000)) == 60, "three quarters came: not shown after a minute");
    check(cloud(20, true, wears(15), until(1000)) == 60, "exactly three quarters came: not shown after a minute");
    check(cloud(20, true, wears(14), never) == 60, "nothing more is asked for: not shown after a minute");
    check(cloud(20, true, wears(14), until(1000)) == 1000, "less than three quarters came: shown while being asked for");
    check(cloud(20, true, wears(14), until(300)) == 314, "not shown once given up");
    check(cloud(20, true, [](int s) { return s < 100 ? 3 : 16; }, until(1000)) == 114, "not shown once three quarters came");
    check(cloud(0, true, wears(0), never) == 5, "an empty list is not waited for 5 s");
    check(cloud(0, false, wears(0), never) == 0, "a list is waited for before the appearance");
    check(cloud(0, true, wears(2), never) == 0, "worn objects without a list wait");

    llworncomplete::ListedWait wait;
    check(!wait.waiting(5, 5, true, false, 100), "complete");
    check(!wait.waiting(4, 5, true, false, 101), "one taken off makes them a cloud again");
    check(wait.waiting(5, 6, true, false, 102), "a list of another size does not start again");
}

void the_messages()
{
    using llworncomplete::messageTime;
    check(messageTime(.02f, .02f, false, 0.) == .02f, "eased without a request");
    check(messageTime(.02f, .02f, true, 0.) == .002f, "not eased");
    check(messageTime(.02f, .02f, true, .149) == .002f, "not eased just before the limit");
    check(messageTime(.02f, .02f, true, .150) == .02f, "messages wait for longer than the limit");
    check(messageTime(.05f, .02f, true, 0.) == .05f, "a pile is not worked off");
}
} // namespace

int main()
{
    try
    {
        nothing_is_asked_while_objects_come_or_nothing_is_missing();
        someone_stuck_has_their_region_asked_until_their_prims_stop_coming();
        what_did_not_come_is_asked_for_four_times_at_most();
        a_region_slow_to_answer_is_waited_for();
        someone_is_awaited_until_given_up();
        one_that_arrives_meanwhile_is_completed_as_well();
        a_region_that_still_sends_is_not_cut_off();
        a_silent_region_is_not_waited_for_because_people_come_and_go();
        a_reload_does_not_end_while_others_are_being_sent();
        those_arriving_are_waited_for_a_while();
        requests_rest_and_leave_the_windows_theirs();
        a_request_ends_when_its_people_leave();
        someone_reset_is_asked_for_whatever_is_missing();
        the_cloud();
        the_messages();
    }
    catch (const std::exception& error)
    {
        std::cerr << "FAIL worn_complete: " << error.what() << '\n';
        return 1;
    }
    std::cout << "PASS worn_complete\n";
}
