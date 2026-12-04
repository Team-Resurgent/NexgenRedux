#pragma once

#include "base/math.h"
#include "base/types.h"

class asIScriptEngine;
class asIScriptContext;
class asIScriptFunction;
class asIScriptObject;
class asITypeInfo;

#include <atomic>
#include <string>
#include <utility>
#include <vector>

namespace nx
{
    // Told of every statement a script runs, and of every error, for a debugger.
    struct ScriptWatcher
    {
        virtual ~ScriptWatcher() = default;
        virtual void line(asIScriptContext* context) = 0;
        virtual void exception(asIScriptContext* context) = 0;
        // A module was made again: what was known of its files may have changed.
        virtual void compiled() = 0;
    };

    // Owns the AngelScript engine. All its memory is tagged MemTag::Script.
    class ScriptHost : NonCopyable
    {
    public:
        ~ScriptHost();

        // Registers strings, arrays, maths and the engine's value types.
        bool init();
        void shutdown();

        asIScriptEngine* engine() { return m_engine; }

        // Registration helper: logs the declaration if a binding is refused.
        bool check(int result, const char* declaration);

        // Code that every module is given. Must stay valid.
        void setPrelude(const char* code) { m_prelude = code; }
        // Keeps a type for as long as the host, so that it isn't made again for each module.
        asITypeInfo* hold(const char* declaration);

        // Compile errors are logged with file, line and column.
        bool compile(const char* module, const char* file, const char* code, size_t length);
        // Other files, put in with the next to be compiled: those that it includes.
        void addSection(const char* file, const char* code, size_t length);
        // Forgets those, when what included them won't be compiled after all.
        void clearSections() { m_sections.clear(); }
        void discard(const char* module);

        // Looks up a function by declaration; nullptr if the module doesn't have it.
        asIScriptFunction* find(const char* module, const char* declaration);
        // A class in a module by name, or nullptr.
        asITypeInfo* findType(const char* module, const char* name);
        // The first class in a module that implements an interface.
        asITypeInfo* findClass(const char* module, const char* interfaceName);

        // Makes a script object, or nullptr. Release it with release().
        asIScriptObject* create(asITypeInfo* type);
        void release(asIScriptObject* object);

        // Runs a function. A script error or a runaway loop stops that call, is logged with its
        // line, and returns false; the engine carries on. Every call here may be made inside another
        // (from something a script called, or while the debugger holds one at a breakpoint), which waits.
        bool call(asIScriptFunction* function);
        bool call(asIScriptFunction* function, float argument);
        bool callInt(asIScriptFunction* function, int& result);
        bool callMethod(asIScriptObject* object, asIScriptFunction* method);
        bool callMethod(asIScriptObject* object, asIScriptFunction* method, float argument);
        bool callMethod(asIScriptObject* object, asIScriptFunction* method, void* argument);
        // A function, or a method bound to its object, with up to two objects and then a number.
        // What it gives back, if it gives back a handle, is held for the caller, who releases it.
        bool callEvent(asIScriptFunction* function, void* first, void* second, const int* number, void** returned = nullptr);
        // A function with any mix of arguments, in order: objects (a handle, or an object passed by
        // reference, such as a string or an array), whole numbers and fractions.
        struct Argument
        {
            Argument(void* value) : object(value) {}
            Argument(int value) : kind(1), number(value) {}
            Argument(float value) : kind(2), fraction(value) {}
            Argument(bool value) : kind(3), number(value ? 1 : 0) {}
            u8 kind = 0;
            void* object = nullptr;
            int number = 0;
            float fraction = 0;
        };
        // What it gives back, if it is a whole number, in answer.
        bool callWith(asIScriptFunction* function, const Argument* arguments, u32 count, int* answer = nullptr);
        // The same for a method; what it gives back, if it is a bool, in answer.
        bool callMethodWith(asIScriptObject* object, asIScriptFunction* method, const Argument* arguments, u32 count, bool* answer = nullptr);

        // For coroutines: a context of their own, with the same limits.
        asIScriptContext* createContext();
        bool resume(asIScriptContext* context, bool& suspended);

        const char* lastError() const { return m_error; }

        // One watcher, or none. It sees every context, coroutines' too.
        void setWatcher(ScriptWatcher* watcher) { m_watcher = watcher; }
        // Counts calls into scripts, so that a watcher can tell one from the next.
        u32 runs() const { return m_runs; }
        // The file a section was read from, where its name is shorter: "blocks/main.as" is "showcase/blocks/main.as".
        void setSource(const char* section, const char* path);
        // The file, or the section's own name.
        const char* sourceOf(const char* section) const;

        // Statements a single call may run before it is treated as stuck.
        void setStatementLimit(u32 statements) { m_statementLimit = statements; }
        // No limit, for a thread's script: it runs until it is done, or this is set, at its next statement.
        void setStop(const std::atomic<bool>* stop) { m_stop = stop; }

        // Some garbage collection, for calling every frame: more when there is more to look at.
        void collectStep();
        // Everything at once, for screen changes.
        void collectAll();

        static const char* version();
        static bool usesNativeCalls();

    private:
        // One call's turn on the context. When a call is already running there, it is put aside for this one and
        // taken back, with its count of statements, when this goes out of scope: after what was given back is read.
        // When nothing is running it only looks at the context's state.
        class Nest : NonCopyable
        {
        public:
            explicit Nest(ScriptHost& host);
            ~Nest();

        private:
            friend class ScriptHost;
            ScriptHost* m_host;
            u32 m_statements = 0;
            bool m_pushed = false;
            bool m_refused = false;
        };
        bool prepare(Nest& nest, asIScriptFunction* function);
        bool prepareMethod(Nest& nest, asIScriptObject* object, asIScriptFunction* method);
        bool setArguments(const Argument* arguments, u32 count);
        bool run();
        bool finished(asIScriptContext* context, int result);
        static void lineCallback(asIScriptContext* context, void* host);
        static void exceptionCallback(asIScriptContext* context, void* host);
        static void messageCallback(const void* message, void* host);

        asIScriptEngine* m_engine = nullptr;
        asIScriptContext* m_context = nullptr;
        static constexpr u32 kHeldTypes = 12;
        u32 m_heldCount = 0;
        const char* m_prelude = nullptr;
        std::vector<std::pair<std::string, std::string>> m_sections;
        asITypeInfo* m_held[kHeldTypes] = {};
        u32 m_statementLimit = 20000000;
        const std::atomic<bool>* m_stop = nullptr;
        u32 m_statements = 0;
        char m_error[256] = {};
        char m_firstError[256] = {};  // of the last compile, for showing where it went wrong
        ScriptWatcher* m_watcher = nullptr;
        u32 m_runs = 0;
        std::vector<std::pair<std::string, std::string>> m_sources;
    };

    // Vec2 and Vec3, with every operator. Called by ScriptHost::init.
    bool bindMath(ScriptHost& host);
    // Facing along a direction, its top towards up: z along forward, as an entity's is.
    Quat lookRotation(const Vec3& forward, const Vec3& up);

    // Calls native functions of many shapes from script and checks what comes back. This is how a
    // platform's calling convention is proved. Returns the number of failures, or -1 if it can't run.
    int runScriptAbiTests(ScriptHost& host, int& checks);
}
