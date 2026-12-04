#include "test.h"

#include "rig.h"

#include "base/memory.h"
#include "script/script_host.h"

#include <chrono>
#include <string.h>

using namespace nx;

namespace
{
    bool compile(ScriptHost& host, const char* code)
    {
        return host.compile("test", "test.as", code, strlen(code));
    }
}

NX_TEST(scriptCallingConvention)
{
    ScriptHost host;
    NX_EXPECT(host.init());
    int checks = 0;
    NX_EXPECT(runScriptAbiTests(host, checks) == 0);
    NX_EXPECT(checks > 25);
    NX_INFO("     AngelScript %s, %s calls, %d checks", ScriptHost::version(), ScriptHost::usesNativeCalls() ? "native" : "generic", checks);
}

NX_TEST(scriptErrorsDontStopTheHost)
{
    ScriptHost host;
    NX_EXPECT(host.init());
    host.setStatementLimit(10000);
    NX_EXPECT(!compile(host, "void broken( {"));
    NX_EXPECT(compile(host,
        "int zero = 0;\n"
        "void divide() {\n int x = 1 / zero;\n}\n"
        "void forever() { while (true) {} }\n"
        "void recurse() { recurse(); }\n"
        "int fine() { return 42; }"));
    NX_EXPECT(!host.call(host.find("test", "void divide()")));
    NX_EXPECT(strstr(host.lastError(), "test.as:3") != nullptr);
    NX_EXPECT(!host.call(host.find("test", "void forever()")));
    NX_EXPECT(strstr(host.lastError(), "endless loop") != nullptr);
    NX_EXPECT(!host.call(host.find("test", "void recurse()")));
    NX_EXPECT(!host.call(host.find("test", "void missing()")));
    int value = 0;
    NX_EXPECT(host.callInt(host.find("test", "int fine()"), value) && value == 42);
}

NX_TEST(scriptMemoryIsReturned)
{
    const size_t before = memStats(MemTag::Script).bytes;
    {
        ScriptHost host;
        NX_EXPECT(host.init());
        size_t settled = 0;
        for (int i = 0; i < 100; i++)
        {
            // A reference cycle, which only the garbage collector can free.
            NX_EXPECT(compile(host, "class Node { Node@ other; array<string> text(50); }\n void run() { Node a; Node b; @a.other = b; @b.other = a; }"));
            NX_EXPECT(host.call(host.find("test", "void run()")));
            host.discard("test");
            host.collectAll();
            if (i == 10)
            {
                settled = memStats(MemTag::Script).bytes;
            }
        }
        NX_EXPECT(memStats(MemTag::Script).bytes <= settled);
    }
    NX_EXPECT(memStats(MemTag::Script).bytes == before);
}

NX_TEST(scriptEngineFitsConsoleBudget)
{
    ScriptHost host;
    NX_EXPECT(host.init());
    NX_EXPECT(memStats(MemTag::Script).bytes > 0);
    NX_EXPECT(memStats(MemTag::Script).bytes < 4 * 1024 * 1024);  // the original Xbox script budget
}

NX_TEST(garbageIsCollectedAsItIsMade)
{
    ScriptHost host;
    NX_EXPECT(host.init());
    NX_EXPECT(compile(host, "class A { A@ other; array<int> data(100); } void main() { for (int i = 0; i < 20; i++) { A a, b; @a.other = b; @b.other = a; } }"));
    asIScriptFunction* function = host.find("test", "void main()");
    size_t settled = 0;
    for (int i = 0; i < 2000; i++)
    {
        NX_EXPECT(host.call(function));
        host.collectStep();
        settled = i == 500 ? memStats(MemTag::Script).bytes : settled;
    }
    NX_EXPECT(memStats(MemTag::Script).bytes < settled * 3 / 2);
    host.shutdown();
}

// The maths the prelude writes in AngelScript (bindings.cpp, NX_SCRIPT_MATHS) gives what the native functions gave,
// and each is timed over a million calls from a script: set NX_SCRIPT_MATHS to 0 and run it again to compare.
NX_TEST(preludeMathsIsRightAndTimed)
{
    test::Rig rig;
    NX_EXPECT(rig.ok);
    rig.host.setStatementLimit(20000000);
    static const char kCode[] =
        "int right()\n"
        "{\n"
        "    return lerp(2, 5, 0.25f) == 2.75f && inverseLerp(2, 5, 3.5f) == 0.5f && inverseLerp(2, 2, 7) == 0 &&\n"
        "        remap(5, 0, 10, 100, 200) == 150 && remap(5, 3, 3, 100, 200) == 100 &&\n"
        "        moveTowards(0, 10, 3) == 3 && moveTowards(9, 10, 3) == 10 && moveTowards(0, -10, 3) == -3 && moveTowards(1, 2, -1) == 0 ? 1 : 0;\n"
        "}\n"
        "float sum = 0;\n"
        "void loop0() { float s = 0; for (int i = 0; i < 1000000; i++) { float x = float(i & 1023) * 0.001f; s += x; } sum = s; }\n"
        "void loop1() { float s = 0; for (int i = 0; i < 1000000; i++) { float x = float(i & 1023) * 0.001f; s += lerp(2, 5, x); } sum = s; }\n"
        "void loop2() { float s = 0; for (int i = 0; i < 1000000; i++) { float x = float(i & 1023) * 0.001f; s += inverseLerp(0.2f, 0.9f, x); } sum = s; }\n"
        "void loop3() { float s = 0; for (int i = 0; i < 1000000; i++) { float x = float(i & 1023) * 0.001f; s += remap(x, 0.1f, 0.9f, 10, 20); } sum = s; }\n"
        "void loop4() { float s = 0; for (int i = 0; i < 1000000; i++) { float x = float(i & 1023) * 0.001f; s += moveTowards(x, 0.5f, 0.1f); } sum = s; }\n";
    NX_EXPECT(rig.host.compile("maths", "maths.as", kCode, strlen(kCode)));
    int right = 0;
    NX_EXPECT(rig.host.callInt(rig.host.find("maths", "int right()"), right) && right == 1);
    struct Loop
    {
        const char* name;
        const char* declaration;
    };
    // The first is the loop alone, to take from the others.
    const Loop loops[] = { { "the loop", "void loop0()" }, { "lerp", "void loop1()" }, { "inverseLerp", "void loop2()" }, { "remap", "void loop3()" },
                           { "moveTowards", "void loop4()" } };
    // Registered by the engine when NX_SCRIPT_MATHS is 0.
    const char* const kind = rig.host.engine()->GetGlobalFunctionByDecl("float lerp(float, float, float)") ? "native" : "in script";
    for (const Loop& loop : loops)
    {
        const auto start = std::chrono::steady_clock::now();
        NX_EXPECT(rig.host.call(rig.host.find("maths", loop.declaration)));
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        NX_INFO("     %-12s %7.1f ms for a million (%s)", loop.name, ms, kind);
    }
    rig.host.discard("maths");
}
