#include <stdarg.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "winternl.h"

#include "steamclient_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(steamclient);

#ifdef __i386__

#define JUMP_SIZE 7

struct redirect
{
    BYTE *from;
    void *to;
};

static struct redirect redirects[128];
static unsigned int redirect_count;
static BOOL dep_forced;

static BOOL is_ceg_game(void)
{
    static int cached = -1;

    if (cached == -1) cached = FindResourceA( NULL, "STEAM_GUIDD", (LPCSTR)RT_RCDATA ) != NULL;
    return cached;
}

static BOOL is_jump( const BYTE *code, const void *target )
{
    return code[0] == 0xb8 && *(void *const *)(code + 1) == target && code[5] == 0xff && code[6] == 0xe0;
}

static BOOL allow_execute( void *addr )
{
    MEMORY_BASIC_INFORMATION info;
    DWORD prot, old;

    if (!VirtualQuery( addr, &info, sizeof(info) ) || info.State != MEM_COMMIT) return FALSE;

    switch (info.Protect & 0xff)
    {
    case PAGE_READONLY: prot = PAGE_EXECUTE_READ; break;
    case PAGE_READWRITE: prot = PAGE_EXECUTE_READWRITE; break;
    case PAGE_WRITECOPY: prot = PAGE_EXECUTE_WRITECOPY; break;
    default: return FALSE;
    }
    prot |= info.Protect & ~0xff;
    return VirtualProtect( addr, 1, prot, &old );
}

static LONG CALLBACK redirect_handler( EXCEPTION_POINTERS *ptrs )
{
    EXCEPTION_RECORD *rec = ptrs->ExceptionRecord;
    unsigned int i;

    if (rec->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || rec->NumberParameters < 2)
        return EXCEPTION_CONTINUE_SEARCH;

    if (rec->ExceptionInformation[1] == ptrs->ContextRecord->Eip)
    {
        for (i = 0; i < redirect_count; i++)
        {
            if ((DWORD)redirects[i].from != ptrs->ContextRecord->Eip) continue;
            ptrs->ContextRecord->Eip = (DWORD)redirects[i].to;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }

    if (dep_forced && rec->ExceptionInformation[0] == EXCEPTION_EXECUTE_FAULT &&
        allow_execute( (void *)rec->ExceptionInformation[1] ))
        return EXCEPTION_CONTINUE_EXECUTION;

    return EXCEPTION_CONTINUE_SEARCH;
}

static void add_redirect( BYTE *from, void *to )
{
    if (redirect_count < ARRAY_SIZE(redirects) && is_jump( from, to ))
    {
        redirects[redirect_count].from = from;
        redirects[redirect_count].to = to;
        redirect_count++;
    }
}

static void find_redirects( HMODULE steamclient, IMAGE_NT_HEADERS *nt )
{
    HMODULE self = GetModuleHandleW( L"lsteamclient.dll" );
    IMAGE_NT_HEADERS *self_nt = RtlImageNtHeader( self );
    const IMAGE_EXPORT_DIRECTORY *exports;
    const DWORD *names, *funcs;
    const WORD *ordinals;
    BYTE *base = (BYTE *)steamclient;
    unsigned int i;
    ULONG size;
    void *to;

    redirect_count = 0;
    if (!(exports = RtlImageDirectoryEntryToData( steamclient, TRUE, IMAGE_DIRECTORY_ENTRY_EXPORT, &size ))) return;

    names = (const DWORD *)(base + exports->AddressOfNames);
    funcs = (const DWORD *)(base + exports->AddressOfFunctions);
    ordinals = (const WORD *)(base + exports->AddressOfNameOrdinals);
    for (i = 0; i < exports->NumberOfNames; i++)
        if ((to = GetProcAddress( self, (const char *)base + names[i] )))
            add_redirect( base + funcs[ordinals[i]], to );

    add_redirect( base + nt->OptionalHeader.AddressOfEntryPoint,
                  (BYTE *)self + self_nt->OptionalHeader.AddressOfEntryPoint );
}

static const BYTE *map_original( HMODULE module, IMAGE_NT_HEADERS **nt )
{
    HANDLE file, mapping;
    WCHAR path[MAX_PATH];
    BYTE *view;
    DWORD len;

    len = GetModuleFileNameW( module, path, ARRAY_SIZE(path) );
    if (!len || len == ARRAY_SIZE(path)) return NULL;

    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return NULL;
    mapping = CreateFileMappingW( file, NULL, PAGE_READONLY, 0, 0, NULL );
    CloseHandle( file );
    if (!mapping) return NULL;
    view = MapViewOfFile( mapping, FILE_MAP_READ, 0, 0, 0 );
    CloseHandle( mapping );
    if (!view) return NULL;

    if (!(*nt = RtlImageNtHeader( (HMODULE)view )))
    {
        UnmapViewOfFile( view );
        return NULL;
    }
    return view;
}

static BOOL read_original( const BYTE *view, IMAGE_NT_HEADERS *nt, DWORD delta, DWORD rva, BYTE *out )
{
    const IMAGE_BASE_RELOCATION *block;
    const BYTE *src, *end;
    ULONG size;

    if (!(src = RtlImageRvaToVa( nt, (HMODULE)view, rva, NULL ))) return FALSE;
    memcpy( out, src, JUMP_SIZE );

    if (!(block = RtlImageDirectoryEntryToData( (HMODULE)view, FALSE, IMAGE_DIRECTORY_ENTRY_BASERELOC, &size )))
        return !delta;

    for (end = (const BYTE *)block + size; (const BYTE *)(block + 1) <= end && block->SizeOfBlock >= sizeof(*block);
         block = (const IMAGE_BASE_RELOCATION *)((const BYTE *)block + block->SizeOfBlock))
    {
        const WORD *entry = (const WORD *)(block + 1);
        unsigned int i, j, count = (block->SizeOfBlock - sizeof(*block)) / sizeof(*entry);

        if (block->VirtualAddress > rva + JUMP_SIZE || block->VirtualAddress + 0x1000 + sizeof(DWORD) < rva) continue;

        for (i = 0; i < count; i++)
        {
            DWORD at = block->VirtualAddress + (entry[i] & 0xfff), value;

            if (entry[i] >> 12 != IMAGE_REL_BASED_HIGHLOW) continue;
            if (at >= rva + JUMP_SIZE || at + sizeof(value) <= rva) continue;

            if (!(src = RtlImageRvaToVa( nt, (HMODULE)view, at, NULL ))) return FALSE;
            memcpy( &value, src, sizeof(value) );
            value += delta;
            for (j = 0; j < sizeof(value); j++)
                if (at + j >= rva && at + j < rva + JUMP_SIZE) out[at + j - rva] = ((BYTE *)&value)[j];
        }
    }
    return TRUE;
}

static BOOL protect_code( void *addr, DWORD size, BOOL writable )
{
    struct steamclient_protect_code_params params = {.addr = addr, .size = size, .writable = writable};
    ULONG flags = 0, dep = MEM_EXECUTE_OPTION_DISABLE;
    DWORD old;

    if (!VirtualProtect( addr, size, PAGE_READONLY, &old )) return FALSE;
    if (STEAMCLIENT_CALL( steamclient_protect_code, &params )) return FALSE;
    if (params._ret) return TRUE;

    NtQueryInformationProcess( GetCurrentProcess(), ProcessExecuteFlags, &flags, sizeof(flags), NULL );
    if (!(flags & MEM_EXECUTE_OPTION_DISABLE))
    {
        dep_forced = TRUE;
        if (NtSetInformationProcess( GetCurrentProcess(), ProcessExecuteFlags, &dep, sizeof(dep) )) return FALSE;
    }
    return !writable || VirtualProtect( addr, size, PAGE_READWRITE, &old );
}

static void lock_code( HMODULE steamclient )
{
    static void *handler;
    BYTE original[ARRAY_SIZE(redirects)][JUMP_SIZE], *base = (BYTE *)steamclient, *text = NULL;
    IMAGE_NT_HEADERS *nt = RtlImageNtHeader( steamclient ), *file_nt;
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION( nt );
    const BYTE *view;
    DWORD size = 0;
    unsigned int i;
    BOOL ok = TRUE;

    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        if (memcmp( sec[i].Name, ".text", 6 )) continue;
        text = base + sec[i].VirtualAddress;
        size = sec[i].Misc.VirtualSize;
        break;
    }
    if (!text) return;

    find_redirects( steamclient, nt );

    if (!(view = map_original( steamclient, &file_nt ))) ok = FALSE;
    for (i = 0; ok && i < redirect_count; i++)
        ok = read_original( view, file_nt, (DWORD)base - file_nt->OptionalHeader.ImageBase,
                            redirects[i].from - base, original[i] );
    if (view) UnmapViewOfFile( view );

    if (ok && !handler) ok = (handler = AddVectoredExceptionHandler( TRUE, redirect_handler )) != NULL;
    if (!ok || !protect_code( text, size, TRUE ))
    {
        ERR( "Couldn't lock steamclient.dll for CEG\n" );
        return;
    }

    for (i = 0; i < redirect_count; i++) memcpy( redirects[i].from, original[i], JUMP_SIZE );
    protect_code( text, size, FALSE );
    TRACE( "Locked steamclient.dll at %p with %u redirects\n", text, redirect_count );
}

void lock_steamclient(void)
{
    static HMODULE self;
    HMODULE steamclient;
    BYTE *create;

    if (!is_ceg_game()) return;
    if (!self) self = GetModuleHandleW( L"lsteamclient.dll" );
    if (!(steamclient = GetModuleHandleW( L"steamclient.dll" ))) return;
    if (!(create = (BYTE *)GetProcAddress( steamclient, "CreateInterface" ))) return;
    if (is_jump( create, GetProcAddress( self, "CreateInterface" ) )) lock_code( steamclient );
}

#else

void lock_steamclient(void)
{
}

#endif
