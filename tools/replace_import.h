// Shared by our small libraries that macOS loads into other programs.
#pragma once
#include <dlfcn.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach/mach.h>

#include <cstdint>
#include <cstring>

// Replaces a function that one library calls in another, by changing the pointer that macOS has set for it. Only calls from this
// library are concerned.
inline void* ReplaceImport(const mach_header_64* header, intptr_t slide, const char* name, void* replacement) {
    const segment_command_64* link = nullptr;
    const symtab_command* symbols = nullptr;
    const dysymtab_command* indirect = nullptr;
    const auto each = [&](auto visit) {
        auto* command = reinterpret_cast<const load_command*>(header + 1);
        for (uint32_t i = 0; i < header->ncmds; ++i, command = reinterpret_cast<const load_command*>(reinterpret_cast<const char*>(command) + command->cmdsize)) visit(command);
    };
    each([&](const load_command* command) {
        if (command->cmd == LC_SEGMENT_64 && !strcmp(reinterpret_cast<const segment_command_64*>(command)->segname, SEG_LINKEDIT)) link = reinterpret_cast<const segment_command_64*>(command);
        if (command->cmd == LC_SYMTAB) symbols = reinterpret_cast<const symtab_command*>(command);
        if (command->cmd == LC_DYSYMTAB) indirect = reinterpret_cast<const dysymtab_command*>(command);
    });
    if (!link || !symbols || !indirect) return nullptr;
    const auto file = [&](uint32_t offset) { return reinterpret_cast<const char*>(slide + link->vmaddr - link->fileoff + offset); };
    const auto* table = reinterpret_cast<const nlist_64*>(file(symbols->symoff));
    const char* const names = file(symbols->stroff);
    const auto* numbers = reinterpret_cast<const uint32_t*>(file(indirect->indirectsymoff));

    void* before = nullptr;
    each([&](const load_command* command) {
        if (command->cmd != LC_SEGMENT_64) return;
        const auto* segment = reinterpret_cast<const segment_command_64*>(command);
        const auto* section = reinterpret_cast<const section_64*>(segment + 1);
        for (uint32_t i = 0; i < segment->nsects; ++i, ++section) {
            const uint32_t type = section->flags & SECTION_TYPE;
            if (type != S_LAZY_SYMBOL_POINTERS && type != S_NON_LAZY_SYMBOL_POINTERS) continue;
            auto** pointers = reinterpret_cast<void**>(slide + section->addr);
            for (size_t k = 0; k < section->size / sizeof(void*); ++k) {
                const uint32_t number = numbers[section->reserved1 + k];
                if (number & (INDIRECT_SYMBOL_ABS | INDIRECT_SYMBOL_LOCAL) || number >= symbols->nsyms) continue;
                if (strcmp(names + table[number].n_un.n_strx, name)) continue;
                const auto page = reinterpret_cast<vm_address_t>(&pointers[k]) & ~static_cast<vm_address_t>(vm_page_size - 1);
                if (vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY)) continue;
                // A pointer that has not been used yet may still lead to macOS's search for the function.
                if (!before) before = dlsym(RTLD_DEFAULT, name + 1);
                if (!before) before = pointers[k];
                __atomic_store_n(&pointers[k], replacement, __ATOMIC_RELEASE);
                if (segment->initprot & VM_PROT_WRITE && !strcmp(segment->segname, "__DATA")) continue;
                vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ);
            }
        }
    });
    return before;
}
