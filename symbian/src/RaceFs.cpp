/*
 * RaceFs.cpp - Symbian file server helpers for the RACE menu (race_gui.h), callable from C.
 * Each call opens its own RFs session, so it is safe from the SDL emulation thread
 * (CCoeEnv::Static() belongs to the application thread and must not be used there).
 */
#include <e32base.h>
#include <f32file.h>

LOCAL_C void NarrowToPath(const char* s, TFileName& out)
{
    out.Zero();
    while (*s && out.Length() < out.MaxLength())
    {
        char c = *s++;
        if (c == '/') c = '\\';
        out.Append(TChar((unsigned char)c));
    }
}

/* letters of the usable drives, e.g. "CEF" (media present, not ROM). returns the count */
extern "C" int race_sym_drives(char* out, int n)
{
    RFs fs;
    int count = 0;
    if (n < 2) return 0;
    if (fs.Connect() != KErrNone) { out[0] = 0; return 0; }
    TDriveList dl;
    if (fs.DriveList(dl) == KErrNone)
    {
        for (TInt i = 0; i < KMaxDrives && count < n - 1; ++i)
        {
            if (!dl[i]) continue;
            TDriveInfo info;
            if (fs.Drive(info, i) != KErrNone) continue;
            if (info.iType == EMediaNotPresent) continue;
            if (info.iDriveAtt & KDriveAttRom) continue;
            out[count++] = (char)('A' + i);
        }
    }
    out[count] = 0;
    fs.Close();
    return count;
}

extern "C" int race_sym_dir_exists(const char* path)
{
    RFs fs;
    int ok = 0;
    if (fs.Connect() != KErrNone) return 0;
    TFileName name;
    NarrowToPath(path, name);
    TEntry e;
    if (fs.Entry(name, e) == KErrNone && e.IsDir()) ok = 1;
    fs.Close();
    return ok;
}

/* "name\n" per file, "name/\n" per directory (8-bit ASCII names only). returns the entry count or -1 */
extern "C" int race_sym_listdir(const char* path, char* out, int outsize)
{
    RFs fs;
    int pos = 0, count = 0;
    if (outsize < 4) return -1;
    if (fs.Connect() != KErrNone) return -1;
    TFileName dir;
    NarrowToPath(path, dir);
    if (dir.Length() && dir[dir.Length() - 1] != '\\')
        dir.Append(TChar('\\'));
    CDir* list = NULL;
    TInt err = fs.GetDir(dir, KEntryAttNormal | KEntryAttDir, ESortByName, list);
    if (err == KErrNone && list)
    {
        for (TInt i = 0; i < list->Count(); ++i)
        {
            const TEntry& e = (*list)[i];
            const TDesC& nm = e.iName;
            const TInt len = nm.Length();
            TBool ok = len > 0;
            if (pos + len + 3 >= outsize) break;
            for (TInt k = 0; k < len; ++k)
            {
                if (nm[k] < 32 || nm[k] > 126) { ok = EFalse; break; }
            }
            if (!ok) continue;
            for (TInt k = 0; k < len; ++k)
                out[pos++] = (char)nm[k];
            if (e.IsDir()) out[pos++] = '/';
            out[pos++] = '\n';
            ++count;
        }
    }
    out[pos] = 0;
    delete list;
    fs.Close();
    return err == KErrNone ? count : -1;
}

/* Heap of the calling thread (the SDL thread, which has its own heap): total size, free bytes, largest free block.
 * Used for the "heap@..." lines in the log to see whether a crash is an out-of-memory problem. */
extern "C" void race_sym_heap(int* size, int* freeTotal, int* largest)
{
    RHeap& h = User::Heap();
    TInt big = 0;
    *freeTotal = h.Available(big);
    *largest = big;
    *size = h.Size();
}
