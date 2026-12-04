#pragma once

#include "platform/platform.h"
#include "base/log.h"

namespace nx
{
    // How every platform keeps its saves, so that a crash or a lost power never loses one: the new one is written whole
    // beside the old ("fresh"), flushed to the disk, and only then put in its place ("kept"). Where it can't be put there
    // in one step (the Xboxes delete the old one first), the fresh one is what is left if the power goes in between, and
    // it is read instead. Each platform gives only these few calls on its own files.
    class SaveFiles
    {
    public:
        enum class Copy : u8 { Kept, Fresh };

        // A save as it was last written whole: the kept copy, or the fresh one where the kept one is missing or empty.
        bool loadSafely(const char* name, FileData& out)
        {
            const bool kept = readCopy(name, Copy::Kept, out);
            if (kept && out.size > 0)
            {
                return true;
            }
            FileData fresh;
            if (!readCopy(name, Copy::Fresh, fresh) || fresh.size == 0)
            {
                return kept;
            }
            NX_WARN("the save %s was being written when the program stopped: the copy written then is read", name);
            out.take(fresh.data, fresh.size);
            fresh.data = nullptr;
            fresh.size = 0;
            return true;
        }

        bool writeSafely(const char* name, const void* data, size_t size)
        {
            // A fresh copy with no kept one beside it may be the only good one: it is put in its place before it is
            // written over.
            if (!hasData(name, Copy::Kept) && hasData(name, Copy::Fresh))
            {
                putInPlace(name);
            }
            return writeFresh(name, data, size) && putInPlace(name);
        }

    protected:
        ~SaveFiles() = default;

        // The whole of one copy; false, saying nothing, where it isn't there or can't be read.
        virtual bool readCopy(const char* name, Copy copy, FileData& out) = 0;
        // Whether a copy is there and has something in it.
        virtual bool hasData(const char* name, Copy copy) = 0;
        // Writes the fresh copy whole, and on the disk before it returns. Says why if it can't.
        virtual bool writeFresh(const char* name, const void* data, size_t size) = 0;
        // Puts the fresh copy in the kept one's place: in one step where the system can.
        virtual bool putInPlace(const char* name) = 0;
    };
}
