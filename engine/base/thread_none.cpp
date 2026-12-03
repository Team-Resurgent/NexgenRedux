#include "base/thread.h"

#ifdef __EMSCRIPTEN__
#include "base/memory.h"

#include <emscripten.h>
#include <emscripten/fiber.h>
#endif

// For a platform without threads: there is only the one, and it never waits. In a browser, what would be a thread can
// still take turns with the frame, as a fiber: its own stack, gone back to each frame for a while.
namespace nx
{
    Mutex::Mutex() : m_storage() {}
    Mutex::~Mutex() = default;
    void Mutex::lock() { (void)m_storage; }
    void Mutex::unlock() {}

    Semaphore::Semaphore() : m_storage() {}
    Semaphore::~Semaphore() = default;
    void Semaphore::post() { (void)m_storage; }
    void Semaphore::wait() {}

    ThreadHandle startThread(ThreadFunction, void*, ThreadPriority)
    {
        return {};
    }

#ifdef __EMSCRIPTEN__
    namespace
    {
        constexpr size_t kStack = 512 * 1024;       // its C stack
        constexpr size_t kUnwound = 256 * 1024;     // what Asyncify keeps of it while it is put aside

        struct Turn
        {
            emscripten_fiber_t fiber;
            ThreadFunction function;
            ThreadFunction onSwitch;
            void* user;
            u8* stack;
            u8* unwound;
            Turn* next;
            bool done;
        };

        emscripten_fiber_t g_frame;          // the frame's own, gone back to
        alignas(16) u8 g_frameUnwound[kUnwound];
        bool g_frameMade = false;
        Turn* g_turns = nullptr;
        Turn* g_current = nullptr;
        double g_due = 0;

        void begin(void* user)
        {
            Turn* t = static_cast<Turn*>(user);
            t->function(t->user);
            t->done = true;
            if (t->onSwitch)
            {
                t->onSwitch(t->user);
            }
            // Never gone back to.
            emscripten_fiber_swap(&t->fiber, &g_frame);
        }

        void run(Turn* t, double until)
        {
            if (!g_frameMade)
            {
                emscripten_fiber_init_from_current_context(&g_frame, g_frameUnwound, sizeof(g_frameUnwound));
                g_frameMade = true;
            }
            g_current = t;
            g_due = until;
            if (t->onSwitch)
            {
                t->onSwitch(t->user);
            }
            emscripten_fiber_swap(&g_frame, &t->fiber);
            g_current = nullptr;
        }
    }

    ThreadHandle startTurns(ThreadFunction function, void* user, ThreadFunction onSwitch)
    {
        Turn* t = static_cast<Turn*>(memAlloc(sizeof(Turn), MemTag::General));
        u8* stack = static_cast<u8*>(memAlloc(kStack, MemTag::General));
        u8* unwound = static_cast<u8*>(memAlloc(kUnwound, MemTag::General));
        if (t == nullptr || stack == nullptr || unwound == nullptr)
        {
            memFree(t);
            memFree(stack);
            memFree(unwound);
            return {};
        }
        *t = Turn{ {}, function, onSwitch, user, stack, unwound, g_turns, false };
        emscripten_fiber_init(&t->fiber, begin, t, stack, kStack, unwound, kUnwound);
        g_turns = t;
        ThreadHandle handle;
        handle.value = t;
        return handle;
    }

    void takeTurns(double seconds)
    {
        if (g_current || g_turns == nullptr)
        {
            return;
        }
        u32 count = 0;
        for (Turn* t = g_turns; t; t = t->next)
        {
            count += t->done ? 0 : 1;
        }
        const double each = count ? seconds * 1000 / count : 0;
        for (Turn* t = g_turns; t; t = t->next)
        {
            if (!t->done)
            {
                run(t, emscripten_get_now() + each);
            }
        }
    }

    bool turnDue() { return g_current && emscripten_get_now() >= g_due; }

    void yieldTurn()
    {
        if (Turn* t = g_current)
        {
            if (t->onSwitch)
            {
                t->onSwitch(t->user);
            }
            emscripten_fiber_swap(&t->fiber, &g_frame);
        }
    }

    // Its turns taken until it has ended, the others' with it.
    void joinThread(ThreadHandle thread)
    {
        Turn* t = static_cast<Turn*>(thread.value);
        if (t == nullptr || g_current == t)
        {
            return;
        }
        while (!t->done && g_current == nullptr)
        {
            takeTurns(0.004);
        }
        for (Turn** at = &g_turns; *at; at = &(*at)->next)
        {
            if (*at == t)
            {
                *at = t->next;
                break;
            }
        }
        memFree(t->stack);
        memFree(t->unwound);
        memFree(t);
    }

    // In a turn, stepping aside until it is time; elsewhere nothing can wait.
    void sleepMilliseconds(u32 milliseconds)
    {
        if (g_current == nullptr)
        {
            return;
        }
        const double until = emscripten_get_now() + milliseconds;
        do
        {
            yieldTurn();
        } while (emscripten_get_now() < until);
    }
#else
    ThreadHandle startTurns(ThreadFunction, void*, ThreadFunction) { return {}; }
    void takeTurns(double) {}
    bool turnDue() { return false; }
    void yieldTurn() {}
    void joinThread(ThreadHandle) {}
    void sleepMilliseconds(u32) {}
#endif
}
