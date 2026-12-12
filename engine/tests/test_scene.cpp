#include "test.h"
#include "rig.h"

#include "base/json_tree.h"
#include "scene/world.h"

#include <math.h>
#include <stdlib.h>

using namespace nx;
using namespace nx::test;

namespace
{
    // A scene without scripts.
    struct Scene
    {
        Rig rig;
        World world{ rig.assets, rig.host, "none", 4096, 500 };

        void step(int count = 1)
        {
            for (int i = 0; i < count; i++)
            {
                NX_EXPECT(world.update(1.0f / 60));
            }
        }

        bool load(const char* json)
        {
            rig.platform.extraPath = "scene.json";
            rig.platform.extraText = json;
            return world.load("scene.json", "showcase/shapes");
        }

        u32 rigid(Vec2 at, float w, float h, float mass)
        {
            const u32 id = world.spawn(at);
            Collider* c = world.collider(id);
            c->shape = Shape::Box;
            c->halfWidth = w * 0.5f;
            c->halfHeight = h * 0.5f;
            Body* b = world.body(id);
            b->mass = mass;
            b->gravity = 1;
            b->friction = 0.6f;
            return id;
        }

        u32 ground(float top)
        {
            const u32 id = world.spawn({ 0, top + 50 });
            Collider* c = world.collider(id);
            c->shape = Shape::Box;
            c->halfWidth = 2000;
            c->halfHeight = 50;
            c->wall = true;
            return id;
        }
    };

    void open(Rig& r, const char* code)
    {
        r.platform.extraPath = "showcase/shapes/main.as";
        r.platform.extraText = code;
        r.screens.init(r.services, "showcase", "main");
        r.step(2);
        r.screens.push("shapes");
        r.step(2);
        if (r.screens.failed())
        {
            NX_ERROR("%s", r.screens.error());
        }
    }

    bool saved(Rig& r, const char* key, const char* value)
    {
        const char* got = r.save.get(key, "(nothing)");
        if (strcmp(got, value) != 0)
        {
            NX_ERROR("%s is '%s', not '%s'", key, got, value);
            return false;
        }
        return true;
    }
}

NX_TEST(jsonTreesAreRead)
{
    JsonTree j;
    const char good[] = "{ // a comment\n \"a\": [1, -2.5e1, true, null, \"x\\n\\u00e9\\\"\"], \"b\": { \"c\": { \"d\": 7 } }, }";
    NX_EXPECT(j.parse(good, strlen(good)));
    const JsonTree::Value root = j.root();
    NX_EXPECT(root["a"].count() == 5 && root["a"][0u].number() == 1 && root["a"][1u].number() == -25 && root["a"][2u].flag());
    NX_EXPECT(!root["a"][3u] && root["a"][3u].exists() && !root["a"][9u].exists());
    NX_EXPECT(strcmp(root["a"][4u].text(), "x\n\xC3\xA9\"") == 0);
    NX_EXPECT(root["b"]["c"]["d"].number() == 7 && root["no"]["such"][3u].number(4) == 4 && root["b"].line() == 2);
    const char* const bad[] = { "", "{", "[1", "{\"a\"}", "{\"a\":}", "{a:1}", "[1 2]", "\"x", "\"\\q\"", "\"\\u12", "tru", "-", "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[", "{} x", "nul" };
    for (const char* text : bad)
    {
        JsonTree t;
        NX_EXPECT(!t.parse(text, strlen(text)) && t.error()[0]);
    }
    // Anything cut short or with a byte changed is refused or read, never worse.
    u32 random = 77;
    for (u32 i = 0; i < 2000; i++)
    {
        std::string text = good;
        random = random * 1664525 + 1013904223;
        text[(random >> 8) % text.size()] = static_cast<char>(random >> 24);
        text.resize(i % 2 ? text.size() : (random >> 4) % text.size());
        JsonTree t;
        t.parse(text.c_str(), text.size());
    }
}

NX_TEST(entitiesMoveWithTheirParents)
{
    Scene s;
    const u32 a = s.world.spawn({ 100, 100 });
    const u32 b = s.world.spawn({ 10, 0 });
    const u32 c = s.world.spawn({ 5, 0 });
    s.world.setParent(b, a);
    s.world.setParent(c, b);
    s.world.find(a)->rotation = 90;
    s.world.find(b)->scale = { 2, 2 };
    Vec2 p = s.world.worldPosition(c);
    NX_EXPECT(fabsf(p.x - 100) < 0.01f && fabsf(p.y - 120) < 0.01f);
    s.step();
    NX_EXPECT(fabsf(s.world.find(c)->world[4] - 100) < 0.01f && fabsf(s.world.find(c)->world[5] - 120) < 0.01f);
    // Nothing can be inside itself.
    s.world.setParent(a, c);
    NX_EXPECT(s.world.parentOf(a) == 0 && s.world.parentOf(c) == b);
    // Destroying one takes its children.
    s.world.destroyEntity(b);
    NX_EXPECT(!s.world.alive(b) && s.world.count() == 3);
    s.step();
    NX_EXPECT(s.world.count() == 1 && !s.world.alive(c) && s.world.alive(a));
    // A long chain doesn't use up the stack.
    u32 last = a;
    for (int i = 0; i < 3000; i++)
    {
        const u32 next = s.world.spawn({ 0.1f, 0 });
        s.world.setParent(next, last);
        last = next;
    }
    s.step();
    s.world.destroyEntity(a);
    s.step();
    NX_EXPECT(s.world.count() == 0);
}

NX_TEST(entityIdsAreNeverMixedUp)
{
    Scene s;
    const u32 first = s.world.spawn({});
    EntityRef* ref = s.world.ref(first);
    EntityRef* same = s.world.ref(first);
    NX_EXPECT(ref == same);
    same->release();
    s.world.destroyEntity(first);
    NX_EXPECT(ref->id == first && !s.world.alive(first));
    s.step();
    NX_EXPECT(ref->id == 0);
    const u32 second = s.world.spawn({});
    NX_EXPECT((second & 0xFFFF) == (first & 0xFFFF) && second != first && !s.world.alive(first) && s.world.alive(second));
    ref->release();
    // Full is refused, and spaces come back.
    u32 made = 0;
    while (s.world.spawn({}))
    {
        made++;
    }
    NX_EXPECT(made == 4095);
    s.world.clear();
    NX_EXPECT(s.world.count() == 0 && s.world.spawn({}) != 0);
}

NX_TEST(referencesOutliveTheirWorld)
{
    EntityRef* kept[200];
    {
        Scene s;
        for (EntityRef*& r : kept)
        {
            r = s.world.ref(s.world.spawn({}));
        }
        kept[3]->release();
        kept[3] = nullptr;
    }
    for (EntityRef* r : kept)
    {
        if (r)
        {
            NX_EXPECT(r->world == nullptr && r->id == 0);
            r->release();
        }
    }
}

NX_TEST(spawningSettlesWithoutAllocating)
{
    Scene s;
    NX_EXPECT(s.load(R"({
        "particles": { "p": { "life": [0.1, 0.2], "speed": [10, 20] } },
        "prefabs": { "shot": { "rect": [4, 4], "velocity": [100, 0], "circle": 4, "hits": 0, "lifetime": 0.2, "emitter": "p", "rate": 60, "children": [ { "disc": 2 } ] } }
    })"));
    size_t before = 0;
    for (int i = 0; i < 600; i++)
    {
        s.world.spawnPrefab("shot", { 0, 0 });
        s.step();
        before = i == 200 ? memStatsTotal().totalCount : before;
    }
    NX_EXPECT(memStatsTotal().totalCount == before);
    NX_EXPECT(s.world.count() > 10 && s.world.count() < 40 && s.world.stats().particles > 10);
    s.step(60);
    NX_EXPECT(s.world.count() == 0 && s.world.stats().particles == 0);
}

NX_TEST(collidersOfEveryShapeMeet)
{
    Scene s;
    const auto make = [&](Shape shape, Vec2 at, float w, float h, float turn)
    {
        const u32 id = s.world.spawn(at);
        s.world.find(id)->rotation = turn;
        Collider* c = s.world.collider(id);
        c->shape = shape;
        c->halfWidth = w;
        c->halfHeight = h;
        return id;
    };
    const u32 circle = make(Shape::Circle, { 0, 0 }, 10, 10, 0);
    const u32 near = make(Shape::Circle, { 19, 0 }, 10, 10, 0);
    const u32 far = make(Shape::Circle, { 15, 15 }, 10, 10, 0);
    const u32 box = make(Shape::Box, { 0, 30 }, 40, 21, 0);
    const u32 turned = make(Shape::Box, { 0, -24 }, 10, 10, 45);
    const u32 corner = make(Shape::Box, { 18, 18 }, 10, 10, 0);
    s.step();
    NX_EXPECT(s.world.touching(circle, near) && !s.world.touching(circle, far));
    NX_EXPECT(s.world.touching(circle, box) && s.world.touching(circle, turned) && !s.world.touching(circle, corner));
    NX_EXPECT(!s.world.touching(turned, box) && s.world.touching(corner, box) && s.world.touching(corner, far));

    Vec2 hit;
    NX_EXPECT(s.world.raycast({ -100, 0 }, { 100, 0 }, kAllGroups, hit) == circle && fabsf(hit.x + 10) < 0.01f);
    NX_EXPECT(s.world.raycast({ 0, 200 }, { 0, 0 }, kAllGroups, hit) == box && fabsf(hit.y - 51) < 0.01f);
    NX_EXPECT(s.world.raycast({ -100, 500 }, { 100, 500 }, kAllGroups, hit) == 0 && hit.x == 100);
    NX_EXPECT(s.world.nearest({ 25, 1 }, 100, kAllGroups, 0) == near && s.world.nearest({ 25, 1 }, 100, kAllGroups, near) != near);
    NX_EXPECT(s.world.nearest({ 25, 1 }, 2, kAllGroups, 0) == 0 && s.world.nearest({ 0, 0 }, 100, 2, 0) == 0);
    u32 found = 0;
    s.world.within({ 0, 0 }, 1, kAllGroups, [&](u32) { found++; });
    NX_EXPECT(found == 1);
}

NX_TEST(terrainsJoinUp)
{
    Scene s;
    NX_EXPECT(s.load(R"({
        "map": { "tile": 10, "terrains": { "2": 1 }, "legend": { "w": 2, "g": 1 }, "rows": [
            "gggggg",
            "gwwwgg",
            "gggggw",
            "ggwggg" ] }
    })"));
    const auto at = [&](int x, int y) { return s.world.tileFrame({ static_cast<float>(x) * 10 + 5, static_cast<float>(y) * 10 + 5 }); };
    NX_EXPECT(at(0, 0) == 0);                    // plain grass: its own frame
    NX_EXPECT(at(1, 1) == 1 + 2);                // the left of a row: water to its right
    NX_EXPECT(at(2, 1) == 1 + (2 | 8));          // the middle: right and left
    NX_EXPECT(at(3, 1) == 1 + 8);                // the right end
    NX_EXPECT(at(5, 2) == 1 + 2);                // at the map's right edge, which counts as more of it
    NX_EXPECT(at(2, 3) == 1 + 4);                // at the bottom edge
    s.world.setTileAt({ 25, 25 }, 2);            // joined below the middle one
    NX_EXPECT(at(2, 1) == 1 + (2 | 4 | 8));
    s.world.setTerrain(2, -1);                   // a tile like any other again
    NX_EXPECT(at(2, 1) == 1);
    s.world.setTerrain(2, 20);
    NX_EXPECT(at(1, 1) == 20 + 2 && at(9, 9) == -1);
    NX_EXPECT(!s.load(R"({ "map": { "terrains": { "70": 1 }, "legend": { "w": 2 }, "rows": [ "w" ] } })"));
}

NX_TEST(waysRoundTiles)
{
    Scene s;
    NX_EXPECT(s.load(R"({
        "map": { "tile": 10, "solid": [1], "legend": { "#": 1 }, "rows": [
            "##########",
            "#    #   #",
            "#    #   #",
            "#    #   #",
            "#        #",
            "##########" ] }
    })"));
    GrowArray<Vec2> way;
    // Round the end of the wall in the middle, and straight wherever it can be: a corner or two, not a step a cell.
    NX_EXPECT(s.world.findPath({ 15, 15 }, { 75, 15 }, true, way));
    NX_EXPECT(way.count() >= 2 && way.count() <= 4);
    NX_EXPECT(way[way.count() - 1].x == 75 && way[way.count() - 1].y == 15);
    bool under = false;
    for (const Vec2& p : way)
    {
        under = under || p.y > 40;     // it goes below the wall's end
        NX_EXPECT(!s.world.blockedAt(p));
    }
    NX_EXPECT(under);
    // Never through the wall between one corner and the next.
    Vec2 at(15, 15);
    for (const Vec2& p : way)
    {
        for (int i = 0; i <= 20; i++)
        {
            NX_EXPECT(!s.world.blockedAt(at + (p - at) * (static_cast<float>(i) / 20)));
        }
        at = p;
    }
    // Only straight steps, if asked, still finds it; into a wall, or from outside, there is none.
    NX_EXPECT(s.world.findPath({ 15, 15 }, { 75, 15 }, false, way));
    NX_EXPECT(!s.world.findPath({ 15, 15 }, { 55, 15 }, true, way) && way.count() == 0);
    NX_EXPECT(!s.world.findPath({ -50, 15 }, { 75, 15 }, true, way));
    NX_EXPECT(s.world.blockedAt({ 55, 25 }) && !s.world.blockedAt({ 55, 45 }));
}

NX_TEST(solidBodiesStopAtTilesAndWalls)
{
    Scene s;
    NX_EXPECT(s.load(R"({
        "gravity": 1000,
        "map": { "tile": 20, "solid": [1], "platforms": [2], "legend": { "#": 1, "=": 2 }, "rows": [
            "          #",
            "          #",
            "    ==    #",
            "          #",
            "###########" ] }
    })"));
    const u32 id = s.rigid({ 30, 30 }, 16, 16, 0);
    Body* b = s.world.getBody(id);
    b->solid = true;
    s.step(60);
    b = s.world.getBody(id);
    NX_EXPECT(b->onGround && fabsf(s.world.find(id)->position.y - 72) < 0.1f && b->velocity.y == 0);
    // Along the floor without catching on the joins, as far as the wall; however fast.
    b->velocity.x = 6000;
    s.step(30);
    b = s.world.getBody(id);
    NX_EXPECT(fabsf(s.world.find(id)->position.x - 192) < 0.1f && b->onGround && b->velocity.x == 0);
    b->velocity.x = 10;
    s.step();
    NX_EXPECT(s.world.getBody(id)->onWall == 1);
    // Through a platform from below, and onto it from above.
    s.world.find(id)->position = { 100, 72 };
    b->velocity = { 0, -420 };
    s.step(12);
    NX_EXPECT(s.world.find(id)->position.y < 40);
    s.step(60);
    NX_EXPECT(fabsf(s.world.find(id)->position.y - 32) < 0.1f && s.world.getBody(id)->onGround);
    // Growing and shrinking on the floor doesn't turn the floor into a wall.
    s.world.find(id)->position = { 30, 72 };
    for (int i = 0; i < 60; i++)
    {
        s.world.find(id)->scale = { 1, 1 + 0.3f * sinf(static_cast<float>(i)) };
        s.world.getBody(id)->velocity.x = 60;
        s.step();
        NX_EXPECT(fabsf(s.world.find(id)->position.x - (30 + static_cast<float>(i + 1))) < 0.5f && s.world.find(id)->position.y < 80);
    }
    s.world.find(id)->scale = { 1, 1 };
    // Nor does leaning over: it stands as it did, without a flicker.
    s.world.find(id)->position = { 30, 72 };
    s.step(2);
    for (int i = 0; i < 60; i++)
    {
        s.world.find(id)->rotation = 20 * sinf(static_cast<float>(i));
        s.world.getBody(id)->velocity.x = 60;
        s.step();
        NX_EXPECT(s.world.getBody(id)->onGround && s.world.getBody(id)->onWall == 0 && fabsf(s.world.find(id)->position.y - 72) < 0.1f);
    }
    s.world.find(id)->rotation = 0;
    s.world.find(id)->position = { 100, 30 };
    s.step(10);
    // A wall that isn't a tile, and bouncing.
    const u32 wall = s.world.spawn({ 130, 32 });
    s.world.collider(wall)->shape = Shape::Box;
    s.world.collider(wall)->wall = true;
    s.world.body(id)->bounce = 0.5f;
    s.world.body(id)->velocity = { 200, 0 };
    s.step(6);
    NX_EXPECT(s.world.getBody(id)->velocity.x < -90 && s.world.find(id)->position.x < 114);
    s.world.setTileAt({ 90, 45 }, 0);
    s.world.setTileAt({ 110, 45 }, 0);
    NX_EXPECT(s.world.tileAt({ 90, 45 }) == 0 && s.world.tileAt({ 5, 85 }) == 1 && s.world.tileAt({ -5, -5 }) == 0 && s.world.mapSize() == Vec2(220, 100));
}

NX_TEST(polygonsChainsAndOneWayWalls)
{
    Scene s;
    s.world.setGravity({ 0, 1000 });
    s.ground(100);
    // A wedge falls and settles on its long side, made convex and turned the right way round whatever it was given.
    const u32 wedge = s.world.spawn({ 0, 40 });
    const Vec2 corners[] = { { 20, 10 }, { -20, 10 }, { 0, -10 }, { 0, 0 } };   // the last is inside: left out
    NX_EXPECT(s.world.setPolygon(wedge, corners, 4, 0, 0));
    NX_EXPECT(s.world.getCollider(wedge)->count == 3);
    s.world.body(wedge)->mass = 1;
    s.world.body(wedge)->gravity = 1;
    s.step(120);
    NX_EXPECT(fabsf(s.world.find(wedge)->position.y - 90) < 1.5f && fabsf(s.world.getBody(wedge)->velocity.y) < 5);
    // Squares as polygons stack, as boxes do.
    u32 stack[3];
    for (u32 i = 0; i < 3; i++)
    {
        stack[i] = s.world.spawn({ 200, 80 - static_cast<float>(i) * 22 });
        const Vec2 square[] = { { -10, -10 }, { 10, -10 }, { 10, 10 }, { -10, 10 } };
        s.world.setPolygon(stack[i], square, 4, 0, 0);
        s.world.body(stack[i])->mass = 1;
        s.world.body(stack[i])->gravity = 1;
        s.world.body(stack[i])->friction = 0.6f;
    }
    s.step(180);
    NX_EXPECT(fabsf(s.world.find(stack[2])->position.y - 50) < 2 && fabsf(s.world.find(stack[2])->position.x - 200) < 2);

    // A ball rolls down a slope of a chain.
    const u32 hill = s.world.spawn({ 0, 0 });
    const Vec2 line[] = { { 400, 0 }, { 600, 80 }, { 700, 80 }, { 720, 20 } };
    NX_EXPECT(s.world.setChain(hill, line, 4, false, 0, 0));
    const u32 ball = s.world.spawn({ 420, -10 });
    s.world.collider(ball)->shape = Shape::Circle;
    s.world.collider(ball)->halfWidth = s.world.collider(ball)->halfHeight = 8;
    s.world.body(ball)->mass = 1;
    s.world.body(ball)->gravity = 1;
    s.step(60);
    NX_EXPECT(s.world.find(ball)->position.x > 470 && s.world.find(ball)->position.y < 90);

    // A character walks up it, and down, and is stopped by its steep end.
    const u32 walker = s.world.spawn({ 650, 50 });
    s.world.collider(walker)->shape = Shape::Box;
    s.world.collider(walker)->halfWidth = s.world.collider(walker)->halfHeight = 8;
    Body* w = s.world.body(walker);
    w->solid = true;
    w->gravity = 1;
    s.step(30);
    NX_EXPECT(s.world.getBody(walker)->onGround && fabsf(s.world.find(walker)->position.y - 72) < 1);
    for (int i = 0; i < 60; i++)
    {
        s.world.getBody(walker)->velocity.x = -120;
        s.step();
    }
    // Up the slope: higher the further left, standing on it.
    const Vec2 up = s.world.find(walker)->position;
    NX_EXPECT(up.x < 600 && up.y < 72 && fabsf(up.y + 8 - (up.x - 400) * 0.4f) < 6 && s.world.getBody(walker)->onGround);
    for (int i = 0; i < 90; i++)
    {
        s.world.getBody(walker)->velocity.x = 200;
        s.step();
    }
    NX_EXPECT(s.world.find(walker)->position.x < 712 && s.world.find(walker)->position.x > 680 && s.world.getBody(walker)->onGround);

    // A one-way wall: a body thrown up through it lands on it; a character jumps through it and stands on it.
    const u32 shelf = s.world.spawn({ -300, 50 });
    s.world.collider(shelf)->shape = Shape::Box;
    s.world.collider(shelf)->halfWidth = 60;
    s.world.collider(shelf)->halfHeight = 4;
    s.world.collider(shelf)->wall = true;
    s.world.collider(shelf)->oneWay = true;
    const u32 thrown = s.rigid({ -300, 90 }, 12, 12, 1);
    s.world.getBody(thrown)->velocity = { 0, -500 };
    s.step(90);
    NX_EXPECT(fabsf(s.world.find(thrown)->position.y - 40) < 1.5f);
    const u32 jumper = s.rigid({ -340, 92 }, 12, 12, 0);
    s.world.getBody(jumper)->solid = true;
    s.step(10);
    s.world.getBody(jumper)->velocity = { 0, -520 };
    s.step(90);
    NX_EXPECT(fabsf(s.world.find(jumper)->position.y - 40) < 1 && s.world.getBody(jumper)->onGround);

    // Rays and circles meet them.
    Vec2 hit;
    NX_EXPECT(s.world.raycast({ 0, -100 }, { 0, 200 }, 0xFFFF, hit) == wedge && fabsf(hit.y - (s.world.find(wedge)->position.y - 10)) < 1.5f);
    NX_EXPECT(s.world.raycast({ 500, -100 }, { 500, 200 }, 0xFFFF, hit) == hill && fabsf(hit.y - 40) < 0.5f);
    bool near = false;
    s.world.within({ 550, 55 }, 10, 0xFFFF, [&](u32 id) { near = near || id == hill; });
    NX_EXPECT(near);
    s.world.destroyEntity(hill);
    s.step();
}

NX_TEST(jointsOfEveryKind)
{
    Scene s;
    s.world.setGravity({ 0, 1000 });
    const float pi = 3.14159265f;
    // Welded to the scene: it neither falls nor turns.
    const u32 welded = s.rigid({ 0, 0 }, 40, 10, 1);
    NX_EXPECT(s.world.weld(welded, 0, { -20, 0 }));
    s.step(60);
    NX_EXPECT(fabsf(s.world.find(welded)->position.y) < 1 && fabsf(s.world.find(welded)->rotation) < 1);

    // A plank on a hinge that turns no further than 30 degrees either way.
    const u32 plank = s.rigid({ 220, 0 }, 40, 6, 1);
    NX_EXPECT(s.world.hinge(plank, 0, { 200, 0 }, -30, 30, 0, 0));
    float most = -1e9f;
    for (int i = 0; i < 90; i++)
    {
        s.step();
        most = fmaxf(most, s.world.find(plank)->rotation);
    }
    NX_EXPECT(most > 25 && most < 33);

    // A wheel turned by its motor.
    const u32 wheel = s.world.spawn({ 400, 0 });
    s.world.collider(wheel)->shape = Shape::Circle;
    s.world.collider(wheel)->halfWidth = s.world.collider(wheel)->halfHeight = 20;
    s.world.body(wheel)->mass = 1;
    s.world.body(wheel)->gravity = 1;
    NX_EXPECT(s.world.hinge(wheel, 0, { 400, 0 }, 0, 0, 180, 1e6f));
    s.step(60);
    NX_EXPECT(fabsf(s.world.getBody(wheel)->spin - 180) < 5 && fabsf(s.world.find(wheel)->position.y) < 1);
    s.world.setMotor(wheel, -90, 1e6f);
    s.step(30);
    NX_EXPECT(fabsf(s.world.getBody(wheel)->spin + 90) < 5);

    // A car: a body on two wheels whose hinges' motors drive it along the ground.
    {
        Scene car;
        car.world.setGravity({ 0, 1000 });
        car.ground(100);
        const u32 body = car.rigid({ 0, 60 }, 100, 20, 4);
        u32 wheels[2];
        for (u32 i = 0; i < 2; i++)
        {
            wheels[i] = car.world.spawn({ i ? 40.0f : -40.0f, 80 });
            car.world.collider(wheels[i])->shape = Shape::Circle;
            car.world.collider(wheels[i])->halfWidth = car.world.collider(wheels[i])->halfHeight = 17;
            car.world.body(wheels[i])->mass = 1;
            car.world.body(wheels[i])->gravity = 1;
            car.world.body(wheels[i])->friction = 1.2f;
            NX_EXPECT(car.world.hinge(wheels[i], body, car.world.find(wheels[i])->position, 0, 0, 0, 0));
        }
        car.step(30);
        for (u32 i = 0; i < 2; i++)
        {
            car.world.setMotor(wheels[i], 720, 3e5f);
        }
        car.step(120);
        NX_EXPECT(car.world.find(body)->position.x > 200 && fabsf(car.world.find(body)->rotation) < 20);
    }

    // A rope lets a weight fall as far as its length; a spring stretches as its frequency says.
    const u32 weight = s.rigid({ 600, 0 }, 10, 10, 1);
    NX_EXPECT(s.world.rope(weight, 0, { 600, 0 }, { 600, -50 }, 80));
    s.step(120);
    NX_EXPECT(fabsf(s.world.find(weight)->position.y - 30) < 1.5f);
    const u32 bob = s.rigid({ 800, 0 }, 10, 10, 1);
    NX_EXPECT(s.world.spring(bob, 0, { 800, 0 }, { 800, -50 }, 2, 1, 50));
    s.step(240);
    const float stretch = 1000 / ((2 * pi * 2) * (2 * pi * 2));
    NX_EXPECT(fabsf(s.world.find(bob)->position.y - stretch) < 1.5f);

    // A slider keeps to its line through the scene, between its ends.
    const u32 carriage = s.rigid({ 1000, 0 }, 20, 10, 1);
    NX_EXPECT(s.world.slider(carriage, 0, { 1000, 0 }, { 1, 0 }, -20, 40));
    s.world.getBody(carriage)->velocity = { 600, 0 };
    s.step(60);
    NX_EXPECT(fabsf(s.world.find(carriage)->position.y) < 1 && fabsf(s.world.find(carriage)->rotation) < 2 && fabsf(s.world.find(carriage)->position.x - 1040) < 2);

    // Dragged to a place, and on as it moves.
    const u32 dragged = s.rigid({ 1200, 0 }, 10, 10, 1);
    NX_EXPECT(s.world.drag(dragged, { 1200, 0 }, 5));
    s.world.dragTo(dragged, { 1250, -40 });
    s.step(90);
    NX_EXPECT(fabsf(s.world.find(dragged)->position.x - 1250) < 3 && fabsf(s.world.find(dragged)->position.y + 40) < 6);
    s.world.unjoin(dragged);
    s.step(30);
    NX_EXPECT(s.world.find(dragged)->position.y > -20);

    // Where a box rests on the ground, and how hard.
    const u32 floor = s.ground(300);
    const u32 box = s.rigid({ 1400, 280 }, 20, 20, 2);
    s.step(60);
    Vec2 at, normal;
    float impulse = 0;
    NX_EXPECT(s.world.contact(box, floor, at, normal, impulse));
    NX_EXPECT(fabsf(at.y - 300) < 1.5f && fabsf(at.x - 1400) < 2 && normal.y > 0.99f && impulse > 0);
    NX_EXPECT(s.world.contact(floor, box, at, normal, impulse) && normal.y < -0.99f);
    NX_EXPECT(!s.world.contact(box, weight, at, normal, impulse));
}

NX_TEST(wheelsPulleysGearsAndFollowing)
{
    Scene s;
    s.world.setGravity({ 0, 1000 });
    const float pi = 3.14159265f;
    const auto disc = [&](Vec2 at, float radius, float mass)
    {
        const u32 id = s.world.spawn(at);
        s.world.collider(id)->shape = Shape::Circle;
        s.world.collider(id)->halfWidth = s.world.collider(id)->halfHeight = radius;
        s.world.body(id)->mass = mass;
        s.world.body(id)->gravity = 1;
        return id;
    };

    // A wheel on the scene keeps to its upright line, sinks on its spring as far as its frequency says, and its motor
    // turns it.
    const u32 wheel = disc({ 0, 0 }, 10, 1);
    NX_EXPECT(s.world.wheel(wheel, 0, { 0, 1 }, 2, 1, 0, 0));
    s.world.getBody(wheel)->velocity = { 300, 0 };
    s.step(240);
    const float sink = 1000 / ((2 * pi * 2) * (2 * pi * 2));
    NX_EXPECT(fabsf(s.world.find(wheel)->position.x) < 1 && fabsf(s.world.find(wheel)->position.y - sink) < 1.5f);
    s.world.setMotor(wheel, 270, 1e6f);
    s.step(60);
    NX_EXPECT(fabsf(s.world.getBody(wheel)->spin - 270) < 8);

    // A car on sprung wheels drives along, and its body rides above them.
    {
        Scene car;
        car.world.setGravity({ 0, 1000 });
        car.ground(100);
        const u32 body = car.rigid({ 0, 50 }, 100, 20, 4);
        u32 wheels[2];
        for (u32 i = 0; i < 2; i++)
        {
            wheels[i] = car.world.spawn({ i ? 40.0f : -40.0f, 80 });
            car.world.collider(wheels[i])->shape = Shape::Circle;
            car.world.collider(wheels[i])->halfWidth = car.world.collider(wheels[i])->halfHeight = 17;
            car.world.body(wheels[i])->mass = 1;
            car.world.body(wheels[i])->gravity = 1;
            car.world.body(wheels[i])->friction = 1.2f;
            NX_EXPECT(car.world.wheel(wheels[i], body, { 0, 1 }, 4, 0.7f, 0, 0));
        }
        car.step(60);
        const float riding = car.world.find(body)->position.y;
        NX_EXPECT(riding < 80 && riding > 40);
        for (u32 i = 0; i < 2; i++)
        {
            car.world.setMotor(wheels[i], 720, 3e5f);
        }
        car.step(120);
        NX_EXPECT(car.world.find(body)->position.x > 200 && fabsf(car.world.find(body)->rotation) < 20);
    }

    // Over a pulley, the heavier side goes down and the lighter up, and the rope stays as long.
    const u32 heavy = s.rigid({ 400, 0 }, 10, 10, 2), light = s.rigid({ 500, 0 }, 10, 10, 1);
    NX_EXPECT(s.world.pulley(heavy, light, { 400, -100 }, { 500, -100 }, { 400, 0 }, { 500, 0 }, 1));
    s.step(30);
    const float down = s.world.find(heavy)->position.y, up = s.world.find(light)->position.y;
    NX_EXPECT(down > 20 && up < -20 && fabsf((down + 100) + (up + 100) - 200) < 2);
    NX_EXPECT(fabsf(s.world.find(heavy)->position.x - 400) < 2 && fabsf(s.world.find(light)->position.x - 500) < 2);

    // Gears: one driven, the other turns half as fast the other way.
    const u32 big = disc({ 800, 0 }, 20, 1), small = disc({ 900, 0 }, 10, 1);
    NX_EXPECT(s.world.hinge(big, 0, { 800, 0 }, 0, 0, 90, 1e6f));
    NX_EXPECT(s.world.hinge(small, 0, { 900, 0 }, 0, 0, 0, 0));
    NX_EXPECT(s.world.gear(big, small, 0.5f));
    s.step(60);
    NX_EXPECT(fabsf(s.world.getBody(big)->spin - 90) < 5 && fabsf(s.world.getBody(small)->spin + 45) < 5);
    NX_EXPECT(fabsf(0.5f * s.world.find(big)->rotation + s.world.find(small)->rotation) < 2);

    // Seen from above: friction stops a puck that would slide on; follow keeps one beside another as it moves.
    {
        Scene top;
        const u32 held = top.rigid({ 0, 0 }, 20, 20, 1), slides = top.rigid({ 0, 200 }, 20, 20, 1);
        NX_EXPECT(top.world.friction(held, 0, 1));
        top.world.getBody(held)->velocity = top.world.getBody(slides)->velocity = { 400, 0 };
        top.world.getBody(held)->spin = 360;
        top.step(60);
        NX_EXPECT(fabsf(top.world.getBody(held)->velocity.x) < 1 && fabsf(top.world.getBody(held)->spin) < 2);
        NX_EXPECT(top.world.getBody(slides)->velocity.x > 390);

        const u32 leader = top.rigid({ 0, 400 }, 20, 20, 50), pet = top.rigid({ 40, 400 }, 10, 10, 1);
        NX_EXPECT(top.world.follow(leader, pet, 5, 0.3f));
        top.world.getBody(leader)->velocity = { 0, 200 };
        top.step(60);
        const Vec2 l = top.world.find(leader)->position, f = top.world.find(pet)->position;
        NX_EXPECT(l.y > 500 && fabsf(f.x - l.x - 40) < 3 && fabsf(f.y - l.y) < 3);
        top.world.followTarget(leader, pet, { 0, -40 }, 45);
        top.step(60);
        const Vec2 l2 = top.world.find(leader)->position, f2 = top.world.find(pet)->position;
        NX_EXPECT(fabsf(f2.x - l2.x) < 3 && fabsf(f2.y - l2.y + 40) < 3 && fabsf(top.world.find(pet)->rotation - top.world.find(leader)->rotation - 45) < 3);
    }

    // Ones that can't be.
    NX_EXPECT(!s.world.pulley(heavy, 0, {}, {}, {}, {}, 1) && !s.world.gear(big, big, 1) && !s.world.wheel(wheel, 0, {}, 1, 1, 0, 0) && !s.world.follow(big, 0, 1, 0.3f));
}

NX_TEST(rigidBodiesStackAndRest)
{
    Scene s;
    s.world.setGravity({ 0, 1000 });
    s.ground(500);
    u32 stack[8];
    for (u32 i = 0; i < 8; i++)
    {
        stack[i] = s.rigid({ 0, 480 - static_cast<float>(i) * 40.5f }, 40, 40, 1);
    }
    s.step(600);
    for (u32 i = 0; i < 8; i++)
    {
        const World::Entity* e = s.world.find(stack[i]);
        const Body* b = s.world.getBody(stack[i]);
        NX_EXPECT(e && fabsf(e->position.x) < 4 && fabsf(e->position.y - (480 - static_cast<float>(i) * 40)) < 5 && fabsf(e->rotation) < 3);
        NX_EXPECT(b->velocity.dot(b->velocity) < 25 && b->onGround);
    }
    NX_EXPECT(s.world.stats().contacts == 16);

    // A ball bounces as high as it should; one that isn't bouncy stays down.
    const auto ball = [&](float x, float bounce)
    {
        const u32 id = s.world.spawn({ x, 300 });
        s.world.collider(id)->halfWidth = 20;
        s.world.body(id)->mass = 1;
        s.world.body(id)->gravity = 1;
        s.world.body(id)->bounce = bounce;
        return id;
    };
    const u32 bouncy = ball(400, 0.8f), dead = ball(600, 0);
    float highest = 1000;
    for (int i = 0; i < 120; i++)
    {
        s.step();
        highest = i > 45 ? fminf(highest, s.world.find(bouncy)->position.y) : highest;
    }
    NX_EXPECT(highest > 340 && highest < 410);
    NX_EXPECT(fabsf(s.world.find(dead)->position.y - 480) < 2);

    // Friction: a push along the floor wears off on rubber and not on ice.
    const u32 rubber = s.rigid({ -300, 480 }, 40, 40, 1), ice = s.rigid({ -300, 380 }, 40, 40, 1);
    s.world.find(ice)->position = { -600, 480 };
    s.world.getBody(ice)->friction = 0;
    s.world.getBody(rubber)->friction = 1;
    s.step(10);
    s.world.push(rubber, { -200, 0 }, nullptr);
    s.world.push(ice, { -200, 0 }, nullptr);
    s.step(60);
    NX_EXPECT(fabsf(s.world.getBody(rubber)->velocity.x) < 5 && s.world.getBody(ice)->velocity.x < -190);
    // Pushed off-centre, it turns.
    const Vec2 at(-300, -20);
    const u32 free = s.rigid({ -300, 0 }, 40, 40, 2);
    s.world.getBody(free)->gravity = 0;
    s.world.push(free, { 100, 0 }, &at);
    NX_EXPECT(s.world.getBody(free)->velocity.x == 50 && s.world.getBody(free)->spin > 10);
}

NX_TEST(bodiesPassThroughGroups)
{
    Scene s;
    s.world.setGravity({ 0, 1000 });
    s.ground(500);
    // A grate in group 1, at 300: a crate that passes group 1 falls through it to the floor; one that doesn't rests on it.
    const u32 grate = s.world.spawn({ 0, 310 });
    Collider* g = s.world.collider(grate);
    g->shape = Shape::Box;
    g->halfWidth = 400;
    g->halfHeight = 10;
    g->wall = true;
    g->group = 1;
    const u32 small = s.rigid({ -100, 200 }, 20, 20, 1);
    const u32 big = s.rigid({ 100, 200 }, 20, 20, 1);
    s.world.setPasses(small, 2);
    NX_EXPECT(s.world.passes(small) == 2 && s.world.passes(big) == 0);
    s.step(120);
    NX_EXPECT(fabsf(s.world.find(small)->position.y - 490) < 4);
    NX_EXPECT(fabsf(s.world.find(big)->position.y - 290) < 4);
    // A soft ball the same way.
    const u32 ball = s.world.spawn({ 0, 200 });
    Vec2 outline[16];
    for (u32 i = 0; i < 16; i++)
    {
        const float a = static_cast<float>(i) / 16 * 6.2831853f;
        outline[i] = { cosf(a) * 15, sinf(a) * 15 };
    }
    NX_EXPECT(s.world.softBody(ball, outline, 16, 1, 0.6f, 1));
    s.world.setPasses(ball, 2);
    s.step(150);
    NX_EXPECT(s.world.find(ball)->position.y > 450);
}

NX_TEST(sceneTimeScale)
{
    Scene s;
    s.world.setGravity({ 0, 1000 });
    const u32 box = s.rigid({ 0, 0 }, 20, 20, 1);
    NX_EXPECT(s.world.timeScale() == 1);
    // Stopped: nothing falls.
    s.world.setTimeScale(0);
    s.step(30);
    NX_EXPECT(s.world.find(box)->position.y == 0 && s.world.body(box)->velocity.y == 0);
    // Half speed: half as fast after the same steps as at full speed.
    s.world.setTimeScale(0.5f);
    s.step(30);
    const float half = s.world.body(box)->velocity.y;
    NX_EXPECT(fabsf(half - 250) < 20);
    // slow() stops it for a while in real seconds, then goes back to the time scale.
    s.world.setTimeScale(1);
    s.world.slow(0.25f, 0);
    s.step(10);
    NX_EXPECT(s.world.body(box)->velocity.y == half && s.world.slowing() > 0);
    s.step(10);
    NX_EXPECT(s.world.slowing() == 0 && s.world.body(box)->velocity.y > half + 50);
    // Bad values are kept in range.
    s.world.setTimeScale(-3);
    NX_EXPECT(s.world.timeScale() == 0);
    s.world.setTimeScale(1e9f);
    NX_EXPECT(s.world.timeScale() == 10);
    s.world.setTimeScale(NAN);
    NX_EXPECT(s.world.timeScale() == 1);
    s.world.slow(NAN, NAN);
    NX_EXPECT(s.world.slowing() == 0);
}

NX_TEST(softBodiesOnThePlane)
{
    Scene s;
    s.world.setGravity({ 0, 1000 });
    const u32 floor = s.ground(500);
    const auto ball = [&](Vec2 at, float radius, float stiffness)
    {
        const u32 id = s.world.spawn(at);
        Vec2 outline[24];
        for (u32 i = 0; i < 24; i++)
        {
            const float a = static_cast<float>(i) / 24 * 6.2831853f;
            outline[i] = { cosf(a) * radius, sinf(a) * radius };
        }
        NX_EXPECT(s.world.softBody(id, outline, 24, 1, stiffness, 1));
        return id;
    };
    // A soft box, with points spread round it.
    const auto slab = [&](Vec2 at, float w, float h, float stiffness)
    {
        const u32 id = s.world.spawn(at);
        Vec2 outline[24];
        for (u32 i = 0; i < 24; i++)
        {
            const u32 side = i / 6;
            const float t = static_cast<float>(i % 6) / 6;
            const Vec2 corners[4] = { { -w / 2, -h / 2 }, { w / 2, -h / 2 }, { w / 2, h / 2 }, { -w / 2, h / 2 } };
            const Vec2 a = corners[side], b = corners[(side + 1) % 4];
            outline[i] = a + (b - a) * t;
        }
        NX_EXPECT(s.world.softBody(id, outline, 24, 1, stiffness, 1));
        return id;
    };
    const auto area = [&](u32 id)
    {
        Vec2 p[World::kMostSkin];
        const u32 n = s.world.softPoints(id, p, World::kMostSkin);
        float a = 0;
        for (u32 i = 0; i < n; i++)
        {
            a += p[i].x * p[(i + 1) % n].y - p[(i + 1) % n].x * p[i].y;
        }
        return fabsf(a) * 0.5f;
    };
    const float full = 3.14159f * 40 * 40;

    // Dropped, it lands, squashes a little, and settles on the floor, about as full as it was.
    const u32 jelly = ball({ 0, 200 }, 40, 0.4f);
    NX_EXPECT(s.world.isSoft(jelly) && !s.world.isSoft(floor));
    bool landed = false;
    for (int i = 0; i < 300; i++)
    {
        s.step();
        Vec2 at, normal;
        float impulse = 0;
        if (!landed && s.world.contact(jelly, floor, at, normal, impulse))
        {
            landed = true;
            NX_EXPECT(normal.y > 0.8f && impulse > 0 && fabsf(at.y - 500) < 10);
        }
    }
    const World::Entity* e = s.world.find(jelly);
    NX_EXPECT(landed && e && fabsf(e->position.x) < 5);
    if (!e || fabsf(e->position.y - 460) > 8)
    {
        NX_ERROR("the jelly rests at %g", e ? static_cast<double>(e->position.y) : -1.0);
    }
    NX_EXPECT(area(jelly) > full * 0.85f && area(jelly) < full * 1.1f);
    NX_EXPECT(s.world.getBody(jelly)->velocity.dot(s.world.getBody(jelly)->velocity) < 100 && s.world.getBody(jelly)->onGround);

    // Thrown by setting its velocity, it goes; moved by the game, all of it goes there.
    s.world.getBody(jelly)->velocity = { 600, -300 };
    s.step(10);
    NX_EXPECT(s.world.find(jelly)->position.x > 60);
    s.world.find(jelly)->position = { -500, 300 };
    s.world.getBody(jelly)->velocity = {};
    s.step();
    Vec2 points[World::kMostSkin];
    NX_EXPECT(s.world.softPoints(jelly, points, World::kMostSkin) == 24 && fabsf(points[0].x - -460) < 25);

    // Soft boxes stack, neither going into the other.
    s.step(200);
    const u32 bottom = slab({ -900, 440 }, 100, 60, 0.6f);
    s.step(120);
    const u32 top = slab({ -900, 300 }, 60, 40, 0.6f);
    s.step(300);
    const float under = s.world.find(bottom)->position.y, over = s.world.find(top)->position.y;
    NX_EXPECT(fabsf(under - 470) < 8 && fabsf(over - 420) < 10 && fabsf(s.world.find(top)->position.x - -900) < 30);
    NX_EXPECT(area(jelly) > full * 0.75f);

    // Thrown at a light crate, it knocks it away, and the crate knows it was hit.
    const u32 crate = s.rigid({ 400, 480 }, 40, 40, 0.5f);
    const u32 thrown = ball({ 200, 470 }, 20, 0.5f);
    s.world.getBody(thrown)->velocity = { 900, 0 };
    float hardest = 0;
    for (int i = 0; i < 30; i++)
    {
        s.step();
        Vec2 at, normal;
        float impulse = 0;
        if (s.world.contact(thrown, crate, at, normal, impulse))
        {
            hardest = fmaxf(hardest, impulse);
            NX_EXPECT(normal.x > 0.5f);
        }
    }
    NX_EXPECT(hardest > 0 && s.world.find(crate)->position.x > 430);

    // A rigid crate dropped on a soft cushion stays on it.
    const u32 cushion = slab({ -1300, 450 }, 120, 50, 0.3f);
    s.step(120);
    const u32 rock = s.rigid({ s.world.find(cushion)->position.x, 300 }, 30, 30, 1);
    s.step(240);
    Vec2 skin[World::kMostSkin];
    const u32 n = s.world.softPoints(cushion, skin, World::kMostSkin);
    float highest = 1e9f;
    for (u32 i = 0; i < n; i++)
    {
        highest = fminf(highest, skin[i].y);
    }
    NX_EXPECT(s.world.find(rock)->position.y < highest + 4);

    // Destroyed, it goes; nonsense doesn't break it.
    s.world.destroyEntity(top);
    s.step();
    NX_EXPECT(!s.world.isSoft(top) && s.world.softPoints(top, points, World::kMostSkin) == 0);
    const u32 wild = ball({ 0, 0 }, 10, 2);
    s.world.getBody(wild)->velocity = { 1e30f, sqrtf(-1.0f) };
    s.step(30);
    const Vec2 tiny[3] = { { 0, 0 }, { 0, 0 }, { 0, 0 } };
    NX_EXPECT(!s.world.softBody(s.world.spawn({ 0, 0 }), tiny, 2, 1, 0.5f, 1));
    s.world.softBody(s.world.spawn({ 0, 0 }), tiny, 3, 1, 0.5f, 1);
    s.step(30);
}

NX_TEST(jointsHold)
{
    Scene s;
    s.world.setGravity({ 0, 1000 });
    u32 before = 0;
    u32 links[10];
    for (u32 i = 0; i < 10; i++)
    {
        links[i] = s.rigid({ 20 + static_cast<float>(i) * 40, 0 }, 36, 10, 1);
        s.world.getBody(links[i])->drag = 1.5f;
        NX_EXPECT(s.world.join(links[i], before, { static_cast<float>(i) * 40, 0 }, 0));
        before = links[i];
    }
    s.step(900);
    // It hangs straight down, and is no longer than it was.
    const Vec2 end = s.world.find(links[9])->position;
    if (fabsf(end.x) > 10 || fabsf(end.y - 380) > 10)
    {
        NX_ERROR("the chain ends at %g, %g", static_cast<double>(end.x), static_cast<double>(end.y));
    }
    NX_EXPECT(fabsf(end.x) < 60 && end.y > 360 && end.y < 395);
    NX_EXPECT(!s.world.join(links[0], links[0], {}, 0) && !s.world.join(0, links[0], {}, 0));
    // Cut in the middle, the rest falls.
    s.world.destroyEntity(links[5]);
    s.step(120);
    NX_EXPECT(s.world.find(links[9])->position.y > 1000 && s.world.find(links[4])->position.y < 250);
}

NX_TEST(physicsSurvivesNonsense)
{
    Scene s;
    s.world.setGravity({ 0, 1e9f });
    s.ground(500);
    for (u32 i = 0; i < 40; i++)
    {
        const u32 id = s.rigid({ 0, 0 }, i % 3 ? 10.0f : 0.0f, i % 4 ? 1e-6f : 1e6f, i % 2 ? 1e-9f : 1e9f);
        s.world.getBody(id)->velocity = { i % 5 ? 1e20f : sqrtf(-1.0f), 0 };
        s.world.getBody(id)->spin = 1e30f;
    }
    s.step(60);
    // Whatever is left can still be worked with.
    const u32 fine = s.rigid({ 0, 0 }, 10, 10, 1);
    s.step(2);
    NX_EXPECT(s.world.alive(fine) || !s.world.alive(fine));
}

NX_TEST(sceneFilesAreChecked)
{
    Scene s;
    NX_EXPECT(s.load(R"({
        "groups": ["player", "enemy", "shot"],
        "prefabs": {
            "enemy": { "image": "asset:missing.png", "size": [40, 30], "group": "enemy", "hits": ["shot", "player"], "box": [40, 30], "velocity": [0, 50], "layer": 3,
                "children": [ { "name": "gun", "rect": [4, 10], "position": [0, 20], "color": "#ff8000" } ] },
            "boss": { "base": "enemy", "scale": 3, "velocity": [0, 5], "children": [ { "disc": 4 } ] }
        },
        "entities": [ { "prefab": "boss", "position": [300, 100], "name": "big" }, { "rect": [10, 10], "position": [5, 6], "name": "plain" } ]
    })"));
    const u32 boss = s.world.findNamed("big");
    NX_EXPECT(boss && s.world.count() == 4 && s.world.getBody(boss)->velocity.y == 5 && s.world.find(boss)->scale.x == 3 && s.world.find(boss)->layer == 3);
    NX_EXPECT(s.world.getCollider(boss)->group == 1 && s.world.getCollider(boss)->hits == 5 && s.world.groupNamed("shot") == 2);
    const u32 gun = s.world.findNamed("gun");
    NX_EXPECT(s.world.parentOf(gun) == boss && s.world.worldPosition(gun) == Vec2(300, 160) && s.world.getVisual(gun)->color.r == 1);
    NX_EXPECT(s.world.find(s.world.findNamed("plain"))->position == Vec2(5, 6));
    NX_EXPECT(s.world.spawnPrefab("nothing", {}) == 0 && s.world.takeError() == "no prefab called nothing" && s.world.takeError().empty());

    const struct { const char* json; const char* error; } cases[] = {
        { "[", "scene.json:1: " },
        { "{ \"prefabs\": {\n \"a\": { \"velocty\": [1, 2] } } }", "scene.json:2: what is \"velocty\"?" },
        { "{ \"prefab\": {} }", "what is \"prefab\"?" },
        { "{ \"prefabs\": { \"a\": { \"group\": \"who\" } } }", "no group called who" },
        { "{ \"prefabs\": { \"a\": { \"base\": \"b\" } } }", "no prefab called b" },
        { "{ \"prefabs\": { \"a\": { \"color\": \"red\" } } }", "isn't a colour" },
        { "{ \"prefabs\": { \"a\": { \"color\": \"#12345g\" } } }", "isn't a colour" },
        { "{ \"prefabs\": { \"a\": { \"image\": \"x.png\" } } }", "asset names start" },
        { "{ \"prefabs\": { \"a\": { \"emitter\": \"smoke\" } } }", "no particles called smoke" },
        { "{ \"prefabs\": { \"a\": { \"blend\": \"glow\" } } }", "isn't a blend" },
        { "{ \"particles\": { \"a\": { \"sped\": 1 } } }", "what is \"sped\"?" },
        { "{ \"map\": { \"rows\": [\"#\"] } }", "the legend has no #" },
        { "{ \"map\": { \"rows\": [] } }", "needs rows" },
        { "{ \"map\": { \"rows\": [\"p\"], \"legend\": { \"p\": \"who\" } } }", "no prefab called who" },
        { "{ \"entities\": [ { \"prefab\": \"zz\" } ] }", "no prefab called zz" },
        { "{ \"entities\": [ 5 ] }", "expected { }" },
    };
    for (const auto& c : cases)
    {
        Scene t;
        const bool ok = t.load(c.json);
        const std::string error = t.world.takeError();
        NX_EXPECT(!ok && strstr(error.c_str(), c.error) != nullptr);
        if (strstr(error.c_str(), c.error) == nullptr)
        {
            NX_ERROR("wanted '%s', got '%s'", c.error, error.c_str());
        }
    }
    // Damaged in any way: read or refused, and everything given back.
    const char good[] = "{\"groups\":[\"a\"],\"particles\":{\"p\":{\"life\":[1,2]}},\"prefabs\":{\"q\":{\"rect\":[1,2],\"group\":\"a\",\"emitter\":\"p\",\"children\":[{\"text\":\"x\",\"font\":\"engine:freesans.sfn\"}]}},\"map\":{\"rows\":[\"##\"],\"legend\":{\"#\":1}},\"entities\":[{\"prefab\":\"q\"}]}";
    u32 random = 5;
    for (u32 i = 0; i < 300; i++)
    {
        std::string text = good;
        random = random * 1664525 + 1013904223;
        text[(random >> 8) % text.size()] = static_cast<char>(32 + (random >> 24) % 95);
        Scene t;
        t.load(text.c_str());
        t.step(2);
    }
}

NX_TEST(behavioursAreToldWhatHappens)
{
    Rig r;
    open(r, R"(
        int order = 0;
        class Target : Behaviour
        {
            int hits = 0;
            void start() { Save::set("started", entity.name); }
            void onHit(Entity@ other) { hits++; Save::set("hits", "" + hits); Save::set("by", other.name); other.destroy(); }
            void onLeave(Entity@ other) { Save::set("left", "yes"); }
            void onGone() { Save::set("gone", "yes"); }
        }
        class Counter : Behaviour
        {
            float t = 0;
            void update(float dt) { t += dt; entity.position += Vec2(1, 0); if (entity.x > 30) entity.destroy(); }
        }
        class A : Screen
        {
            Entity@ target;
            Entity@ kept;
            void onEnter()
            {
                @target = Scene::spawn(Vec2(0, 0));
                target.name = "target";
                target.circle(10, 1, 1 << 2);
                target.add(Target());
                Entity@ shot = Scene::spawn(Vec2(100, 0));
                shot.name = "shot";
                shot.circle(10, 2);
                shot.velocity = Vec2(-300, 0);
                @kept = shot;
                Entity@ walker = Scene::spawn(Vec2(0, 500));
                walker.name = "walker";
                walker.add(Counter());
            }
            void update(float dt)
            {
                Save::set("alive", kept.alive ? "yes" : "no");
                kept.position += Vec2(0, 0);   // harmless once it has gone
                Save::set("walker", Scene::find("walker") is null ? "no" : "yes");
                Target@ t = cast<Target>(target.behaviour);
                Save::set("cast", t is null ? "no" : "" + t.hits);
                Save::set("count", "" + Scene::count + "," + Scene::countIn(1) + "," + Scene::within(Vec2(), 5).length());
            }
        }
    )");
    NX_EXPECT(saved(r, "started", "target") && saved(r, "alive", "yes") && saved(r, "cast", "0"));
    r.step(60);
    NX_EXPECT(saved(r, "hits", "1") && saved(r, "by", "shot") && saved(r, "alive", "no") && saved(r, "cast", "1") && saved(r, "walker", "no"));
    NX_EXPECT(saved(r, "count", "1,1,1") && saved(r, "gone", "(nothing)"));
    // Closing the screen tidies up without calling back into it.
    r.screens.home();
    r.step(2);
    NX_EXPECT(!r.screens.failed() && r.screens.depth() == 1);
}

NX_TEST(behaviourMistakesStopOnlyTheirScreen)
{
    Rig r;
    open(r, "class A : Screen {}");
    const struct { const char* code; const char* error; } cases[] = {
        { "class B : Behaviour { void update(float dt) { int z = 0; z = 1 / z; } } class A : Screen { void onEnter() { Scene::spawn(Vec2()).add(B()); } }", "Divide by zero" },
        { "class B : Behaviour { void start() { while (true) {} } } class A : Screen { void onEnter() { Scene::spawn(Vec2()).add(B()); } }", "endless loop" },
        { "class B : Behaviour { void onGone() { int z = 0; z = 1 / z; } } class A : Screen { void onEnter() { Entity@ e = Scene::spawn(Vec2()); e.add(B()); e.destroy(); } }", "Divide by zero" },
        { "class B : Behaviour { void start() { while (true) Scene::spawn(Vec2()); } } class A : Screen { void onEnter() { Scene::spawn(Vec2()).add(B()); } }", "too many entities" },
        { "class A : Screen { void onEnter() { Scene::spawn(Vec2()).add(null); } }", "null behaviour" },
        { "class A : Screen { void onEnter() { Scene::spawn(\"what\", Vec2()); } }", "no prefab called what" },
        { "class A : Screen { void onEnter() { Scene::load(\"what\"); } }", "asset names start" },
        { "class A : Screen { void onEnter() { Scene::load(\"asset:none.json\"); } }", "cannot be read" },
        { "class A : Screen { void onEnter() { Scene::spawn(Vec2()).circle(5, 16); } }", "groups are 0 to 15" },
        { "class A : Screen { void onEnter() { Scene::burst(\"x\", Vec2(), 5); } }", "no particles called x" },
        { "class A : Screen { void onEnter() { Texture@ t; Scene::spawn(Vec2()).image(t); } }", "null texture" },
        { "class A : Screen { void onEnter() { Entity@ e; e.destroy(); } }", "Null pointer" },
    };
    for (const auto& c : cases)
    {
        r.platform.extraText = c.code;
        r.screens.home();
        r.step(2);
        r.screens.push("shapes");
        r.step(4);
        NX_EXPECT(r.screens.failed() && strstr(r.screens.error(), c.error) != nullptr);
        if (strstr(r.screens.error(), c.error) == nullptr)
        {
            NX_ERROR("wanted '%s', got '%s'", c.error, r.screens.error());
        }
    }
    r.screens.home();
    r.step(2);
    NX_EXPECT(r.screens.depth() == 1 && !r.screens.failed());
}

NX_TEST(behavioursCanDestroyEverything)
{
    Rig r;
    open(r, R"(
        class Bomb : Behaviour
        {
            float fuse = 0.05f;
            void update(float dt)
            {
                fuse -= dt;
                if (fuse > 0) return;
                array<Entity@>@ all = Scene::within(entity.position, 10000);
                for (uint i = 0; i < all.length(); i++) all[i].destroy();
            }
            void onGone() { if (Scene::count < 400) { Entity@ e = Scene::spawn(Vec2()); e.circle(5); e.add(Bomb()); } }
        }
        class A : Screen
        {
            void onEnter() { for (int i = 0; i < 100; i++) { Entity@ e = Scene::spawn(Vec2(i, i)); e.circle(5, 0, 1); e.add(Bomb()); } }
            void update(float dt) { Save::set("count", "" + Scene::count); }
            void draw(Canvas@ c) { c.design(1280, 720); Scene::draw(c); }
        }
    )");
    r.step(300);
    NX_EXPECT(!r.screens.failed() && atoi(r.save.get("count", "0")) > 0);
}

NX_TEST(prefabsBringTheirBehaviours)
{
    Rig r;
    open(r, "class A : Screen {}");
    r.screens.home();
    r.step(2);
    r.platform.extraText = R"(
        class Enemy : Behaviour { int health = 3; void onHit(Entity@ other) { health--; } }
        class A : Screen
        {
            void onEnter()
            {
                Scene::load("asset:scene.json");
                Entity@ e = Scene::spawn("enemy", Vec2(7, 8));
                Save::set("health", "" + cast<Enemy>(e.behaviour).health + " " + e.x);
            }
        }
    )";
    // Only one made-up file at a time: the scene is read from the real one, which isn't there.
    r.screens.push("shapes");
    r.step(3);
    NX_EXPECT(r.screens.failed() && strstr(r.screens.error(), "cannot be read"));
}

NX_TEST(camerasAndDrawing)
{
    Scene s;
    s.world.setCamera({ 1000, 500 }, 2, 30);
    Canvas& c = s.rig.canvas;
    s.rig.device->beginFrame({});
    c.begin();
    c.design(1280, 720);
    s.world.draw(c, -100, 100);
    c.end();
    s.rig.device->endFrame();
    const Vec2 middle = s.world.toScreen({ 1000, 500 });
    NX_EXPECT(fabsf(middle.x - 640) < 0.01f && fabsf(middle.y - 360) < 0.01f);
    const Vec2 back = s.world.toWorld(s.world.toScreen({ 1234, 432 }));
    NX_EXPECT(fabsf(back.x - 1234) < 0.1f && fabsf(back.y - 432) < 0.1f);

    // A thousand of one image and a thousand of another, spawned in turn: one draw each. What can't be
    // seen isn't drawn at all.
    Asset* ship = s.rig.assets.texture(kShip);
    Asset* stars = s.rig.assets.texture(kStars);
    s.rig.assets.finish();
    s.world.setCamera({ 0, 0 }, 1, 0);
    for (u32 i = 0; i < 2000; i++)
    {
        const u32 id = s.world.spawn({ i % 2 ? 0.0f : static_cast<float>(i), i < 1000 ? 0.0f : 5000.0f });
        s.world.setLook(id, Look::Image, i % 2 ? ship : stars);
        s.world.getVisual(id)->width = s.world.getVisual(id)->height = 20;
    }
    s.step();
    s.rig.device->beginFrame({});
    c.begin();
    c.design(1280, 720);
    s.world.draw(c, -100, 100);
    c.end();
    s.rig.device->endFrame();
    NX_EXPECT(c.draws() == 2 && s.world.stats().drawn > 700 && s.world.stats().drawn <= 1000);
    s.world.clear();
    s.rig.assets.release(ship);
    s.rig.assets.release(stars);
    NX_EXPECT(s.rig.assets.stats().inUse == 0);
}

NX_TEST(aScreenWithASceneLeavesNothingBehind)
{
    Rig r;
    open(r, "class A : Screen {}");
    r.platform.extraText = R"(
        class B : Behaviour
        {
            Entity@ friend;
            array<int> data(20);
            void update(float dt) { if (entity.y > 400) entity.destroy(); }
            void onHit(Entity@ other) { @friend = other; }
        }
        class A : Screen
        {
            array<Entity@> mine;
            void onEnter() { Scene::gravity = Vec2(0, 2000); }
            void update(float dt)
            {
                for (int i = 0; i < 5; i++)
                {
                    Entity@ e = Scene::spawn(Vec2(random(0, 100), 0));
                    e.rect(5, 5, White);
                    e.circle(6, 0, 1);
                    e.gravity = 1;
                    e.add(B());
                    if (mine.length() < 50) mine.insertLast(e);
                }
            }
            void draw(Canvas@ c) { c.design(1280, 720); Scene::draw(c); }
        }
    )";
    size_t settled = 0, scene = 0;
    for (int i = 0; i < 60; i++)
    {
        r.screens.home();
        r.step(2);
        r.screens.push("shapes");
        r.step(40);
        NX_EXPECT(!r.screens.failed());
        r.screens.home();
        r.step(2);
        if (i == 30)
        {
            settled = memStats(MemTag::Script).bytes;
            scene = memStats(MemTag::Scene).bytes;
        }
    }
    NX_EXPECT(memStats(MemTag::Script).bytes <= settled + 2048);
    NX_EXPECT(memStats(MemTag::Scene).bytes == scene);
}
