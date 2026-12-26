// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
// Ported to C++ from Aurora Viewer (app/worn_complete.rs, app/interest_list.rs and scene/loading.rs as of 2026-12-22,
// PR 5497, Rohacan Hirons and the Aurora Viewer contributors, GPL-3.0-or-later).  See NOTICE.md.
/**
 * @file llworncomplete.h
 * @brief People left without what they wear: found, asked for, and waited for.
 *
 * In a busy region the simulator stops sending before everyone around has all they wear, and does not catch up by
 * itself.  The list in a person's AvatarAppearance tells which objects never came.  What brings them is the interest
 * list's "360" mode, the one Area Search and the 360 photo ask for.
 *
 * So, once a second, the people within the draw distance are compared with their lists, which asks nothing of anyone.
 * When some have missed as many objects for STUCK and the others are not arriving any more, their region alone is asked
 * for everything, until nothing is missing and their prims have stopped coming (SETTLED), or until the region has
 * nothing more to send (QUIET); then it is told the usual mode again.  What did not come is asked for again three times
 * at most while its wearer stays (RETRY).  Meanwhile someone of whom less than three quarters has come stays a cloud.
 *
 * How many prims an object has is not known: one that came without its linked prims looks complete.
 *
 * The first part is free of the viewer (scripts/tests/worn_complete.cpp runs it); times are in seconds.
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace llworncomplete
{
constexpr double LOOK = 1.0;
constexpr double STUCK = 10.0;       // missing as many objects for this long: they are not on their way
constexpr double STUCK_LONG = 25.0;  // the others still arriving are waited for no longer: in a busy place someone always is
constexpr double SETTLED = 5.0;      // no prim of theirs came for this long: they are complete
constexpr double QUIET = 15.0;       // the region sent fewer than TRICKLE new objects for this long: it has no more
constexpr double UNANSWERED = 45.0;  // a region that has sent nothing yet is waited for longer
constexpr std::size_t TRICKLE = 30;
constexpr double LONGEST = 300.0;    // a request lasts no longer, should the region never be quiet
constexpr double REST = 30.0;        // and another does not follow before this
// after each request that left someone without something, how long before the next for the same; after the last, none
constexpr double RETRY[] = { REST, REST, 240.0 };
constexpr unsigned SHOWN_AFTER = 3;  // requests that failed before someone is shown as they are...
constexpr double HOLD = 300.0;       // ...or how long after they first missed something
constexpr double RELOADED = 20.0;    // someone reset misses nothing that is known of: waited for at least this long
constexpr int HUD_FIRST = 31;        // attachment points of the HUDs, never sent to anyone but their wearer
constexpr int HUD_LAST = 38;

constexpr double MAX_WAIT = 60.0;    // someone is shown with what has come after this...
constexpr double AFTER_HOLD = 15.0;  // ...counted again from the last time too little had come (ListedWait)
constexpr double LIST_WAIT = 5.0;    // an empty list is often followed by the real one

constexpr double RUSH = 30.0;        // how long the messages that follow a request are eased
constexpr float RUSH_TIME = 0.002f;  // what a frame gives them then
constexpr double RUSH_LAG = 0.150;   // messages waiting for longer than this get the usual time again

// Someone within the draw distance, and the listed objects of theirs that are nowhere in the viewer.
template <typename Id>
struct Person
{
    Id id;
    std::uint64_t region;
    std::vector<Id> missing;
};

// What a look changed, for the log.
struct Change
{
    enum Kind { STARTED, ENDED } kind;
    std::size_t people;
    std::size_t missing;
    std::size_t prims;
    bool operator==(const Change&) const = default;
};

// Which regions to ask for everything, and for whom.
template <typename Id>
class Completion
{
public:
    // the regions everything is asked of, sorted
    std::vector<std::uint64_t> regions() const
    {
        std::vector<std::uint64_t> regions;
        if (mRequest)
        {
            for (const auto& [id, region] : mRequest->people)
            {
                regions.push_back(region);
            }
            std::sort(regions.begin(), regions.end());
            regions.erase(std::unique(regions.begin(), regions.end()), regions.end());
        }
        return regions;
    }

    // Reset Mesh LOD: the same request, whatever is known to be missing
    void reload(const Id& id, std::uint64_t region, double now)
    {
        mAsked.erase(id);
        People people;
        if (mRequest)
        {
            people = std::move(mRequest->people);
        }
        people[id] = region;
        mRequest.emplace(std::move(people), RELOADED, now);
    }

    // Every LOOK.  here(id): still in the world; prims(id): the prims of what they wear; objects(regions): how many
    // objects these regions have sent; everything: a window already asks for everything.
    template <typename Here, typename Prims, typename Objects>
    std::optional<Change> look(const std::vector<Person<Id>>& around, Here here, Prims prims, Objects objects, bool everything,
                               double now)
    {
        std::erase_if(mAsked, [&](const auto& asked) { return !here(asked.first); });

        // those that miss something which is not given up, or may be asked for again
        std::vector<std::pair<const Person<Id>*, std::size_t>> wanting;
        for (const Person<Id>& person : around)
        {
            const auto asked = mAsked.find(person.id);
            const bool given_up = asked != mAsked.end() && !asked->second.again(now);
            const std::size_t missing = std::count_if(person.missing.begin(), person.missing.end(),
                [&](const Id& id) { return !given_up || !asked->second.objects.contains(id); });
            if (missing)
            {
                wanting.emplace_back(&person, missing);
            }
        }

        const std::vector<std::uint64_t> asked_regions = regions();
        const auto is_asked = [&](const Person<Id>& person)
            { return std::binary_search(asked_regions.begin(), asked_regions.end(), person.region); };
        if (mRequest)
        {
            Request& request = *mRequest;
            std::erase_if(request.people, [&](const auto& entry)
                { return std::none_of(around.begin(), around.end(), [&](const Person<Id>& person) { return person.id == entry.first; }); });
            std::size_t missing = 0;
            for (const auto& [person, count] : wanting)
            {
                if (is_asked(*person))
                {
                    request.people[person->id] = person->region; // those that came since are being sent as well
                    missing += count;
                }
            }
            std::size_t worn = 0;
            for (const auto& [id, region] : request.people)
            {
                worn += prims(id);
            }
            request.see(worn, objects(asked_regions), now);
            if (!request.over(missing, now))
            {
                return std::nullopt;
            }
            if (!request.people.empty())
            {
                for (const Person<Id>& person : around)
                {
                    if (is_asked(person) && !person.missing.empty())
                    {
                        GivenUp& given_up = mAsked[person.id];
                        given_up.objects.insert(person.missing.begin(), person.missing.end());
                        ++given_up.requests;
                        given_up.last = now;
                    }
                }
            }
            const Change change{ Change::ENDED, request.people.size(), missing, request.prims };
            mRequest.reset();
            mWatched.clear();
            mEnded = now;
            return change;
        }

        std::erase_if(mWatched, [&](const auto& watched)
            { return std::none_of(wanting.begin(), wanting.end(), [&](const auto& entry) { return entry.first->id == watched.first; }); });
        std::size_t stuck = 0;
        std::size_t stuck_long = 0;
        std::size_t missing = 0;
        for (const auto& [person, count] : wanting)
        {
            Watched& watched = mWatched.try_emplace(person->id, Watched{ count, now }).first->second;
            if (watched.missing != count)
            {
                watched = { count, now };
            }
            stuck += now - watched.since >= STUCK;
            stuck_long += now - watched.since >= STUCK_LONG;
            missing += count;
        }
        const bool rested = !mEnded || now - *mEnded >= REST;
        if (everything || !rested || !stuck || (stuck < wanting.size() && !stuck_long))
        {
            return std::nullopt;
        }
        People people; // those still arriving as well: the region is asked anyway
        for (const auto& [person, count] : wanting)
        {
            people[person->id] = person->region;
        }
        const Change change{ Change::STARTED, people.size(), missing, 0 };
        mRequest.emplace(std::move(people), 0.0, now);
        return change;
    }

    // Those of around whose missing objects may still come, after a look.
    std::unordered_set<Id> awaited(const std::vector<Person<Id>>& around, double now)
    {
        std::unordered_set<Id> missing;
        std::unordered_set<Id> awaited;
        for (const Person<Id>& person : around)
        {
            if (person.missing.empty())
            {
                continue;
            }
            missing.insert(person.id);
            const double first = mFirst.try_emplace(person.id, now).first->second;
            const auto asked = mAsked.find(person.id);
            const bool given_up = asked != mAsked.end() && asked->second.requests >= SHOWN_AFTER;
            if (!given_up && now - first < HOLD)
            {
                awaited.insert(person.id);
            }
        }
        std::erase_if(mFirst, [&](const auto& first) { return !missing.contains(first.first); });
        return awaited;
    }

private:
    using People = std::unordered_map<Id, std::uint64_t>; // and their region

    struct Request
    {
        People people;
        double least; // it does not end before
        double since;
        std::size_t prims = 0; // of what they wear, and when one last came
        double came;
        std::optional<std::size_t> objects; // of the regions asked, when TRICKLE more last came...
        double flowed;
        bool answered = false; // ...which they did at least once

        Request(People&& people, double least, double now)
            : people(std::move(people)), least(least), since(now), came(now), flowed(now) {}

        void see(std::size_t prims_now, std::size_t objects_now, double now)
        {
            if (prims_now != prims)
            {
                prims = prims_now;
                came = now;
            }
            const std::size_t before = objects.value_or(objects_now);
            if (objects_now >= before + TRICKLE)
            {
                objects = objects_now;
                flowed = now;
                answered = true;
            }
            else
            {
                objects = std::min(before, objects_now);
            }
        }

        bool over(std::size_t missing, double now) const
        {
            const bool settled = !missing && now - came >= SETTLED;
            const bool quiet = now - flowed >= (answered ? QUIET : UNANSWERED);
            return people.empty() || (now - since >= least && (settled || quiet)) || now - since >= LONGEST;
        }
    };

    // what was asked for and did not come
    struct GivenUp
    {
        std::unordered_set<Id> objects;
        unsigned requests = 0;
        double last = 0.0;

        bool again(double now) const
        {
            return requests >= 1 && requests <= std::size(RETRY) && now - last >= RETRY[requests - 1];
        }
    };

    struct Watched
    {
        std::size_t missing;
        double since;
    };

    std::unordered_map<Id, Watched> mWatched; // how many objects each misses, since when
    std::unordered_map<Id, GivenUp> mAsked;
    std::unordered_map<Id, double> mFirst;    // when each first missed something
    std::optional<Request> mRequest;
    std::optional<double> mEnded;
};

// How long someone stays a cloud for the worn objects their list names, until they have shown once.
class ListedWait
{
public:
    // worn: how many came; listed: how many the list names; appeared: their appearance came;
    // awaited: what is missing may still come (Completion::awaited)
    bool waiting(int worn, int listed, bool appeared, bool awaited, double now)
    {
        if (!mFirst)
        {
            mFirst = now;
        }
        if (listed != mListed)
        {
            mListed = listed; // a list of another size starts again
            mAllCame = false;
        }
        if (awaited && worn * 4 < listed * 3)
        {
            mHeld = now;
        }
        bool expecting = false;
        if (listed > 0)
        {
            mAllCame |= worn >= listed;
            expecting = !mAllCame;
        }
        else if (!worn && appeared)
        {
            if (!mUnlisted)
            {
                mUnlisted = now;
            }
            expecting = now - *mUnlisted < LIST_WAIT;
        }
        const bool held = mHeld && now - *mHeld < AFTER_HOLD;
        return expecting && (now - *mFirst < MAX_WAIT || held);
    }

private:
    std::optional<double> mFirst;
    std::optional<double> mUnlisted;
    std::optional<double> mHeld;
    int mListed = 0;
    bool mAllCame = false;
};

// The time a frame gives the messages: less while a region answers a request, so that the picture does not freeze.
// usual: the time it would give; normal: what it gives when nothing piles up; backlog: for how long messages have been waiting.
inline float messageTime(float usual, float normal, bool rush, double backlog)
{
    return rush && backlog < RUSH_LAG && usual <= normal ? std::min(usual, RUSH_TIME) : usual;
}
} // namespace llworncomplete
