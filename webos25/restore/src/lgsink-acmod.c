/* LG's audio sink builds two start events per stream, one for LG's mixer and one for the
 * path past it, and hands both to its DSP with module_appsrc_push_event. The sinks of
 * webOS 23 (13.30.50), 24 (C2 23.25.55) and 26 (C6 43.21.79) do, and import all three
 * functions below. Only this library's import is replaced, in our own process, and
 * nothing on the TV's disk changes.
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#define _GNU_SOURCE
#include "lgsink-acmod.h"
#include <glib.h>
#include <link.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef LGSINK_NAME
#define LGSINK_NAME "/libgstlgaudiosink.so"
#endif
#define ACMOD_7_1 21

typedef int (*PushEvent) (void *appsrc, void *event);
typedef const char *(*EventName) (void *event);
typedef int (*SetInt) (void *event, const char *name, int value);

enum { PUSH_EVENT, EVENT_NAME, SET_INT, SLOTS };
static const char *const slot_names[SLOTS] = {
  "module_appsrc_push_event", "aud_event_name", "aud_event_value_set_int"
};

typedef struct
{
  void **slot[SLOTS];
  uintptr_t relro, relro_end;   /* read-only once the library is loaded */
} Imports;

static GMutex lock;
static int (*hook_wanted) (void);
static PushEvent push_event;
static EventName event_name;
static SetInt set_int;

static int
hooked_push_event (void *appsrc, void *event)
{
  const char *name = event_name (event);

  if (name != NULL && !strcmp (name, "first") && hook_wanted ())
    set_int (event, "acmod", ACMOD_7_1);
  return push_event (appsrc, event);
}

static int
find_imports (struct dl_phdr_info *info, size_t size, void *data)
{
  Imports *imports = data;
  const ElfW (Dyn) *dyn = NULL;
  const ElfW (Sym) *symbols = NULL;
  const char *strings = NULL;
  uintptr_t relocs = 0;
  size_t bytes = 0, entry = sizeof (ElfW (Rel)), page = (size_t) sysconf (_SC_PAGESIZE);
  (void) size;

  if (info->dlpi_name == NULL || !g_str_has_suffix (info->dlpi_name, LGSINK_NAME))
    return 0;
  for (int i = 0; i < info->dlpi_phnum; i++) {
    const ElfW (Phdr) *header = &info->dlpi_phdr[i];

    if (header->p_type == PT_DYNAMIC) {
      dyn = (const void *) (info->dlpi_addr + header->p_vaddr);
    } else if (header->p_type == PT_GNU_RELRO) {
      imports->relro = (info->dlpi_addr + header->p_vaddr) & ~(page - 1);
      imports->relro_end = (info->dlpi_addr + header->p_vaddr + header->p_memsz) & ~(page - 1);
    }
  }
  for (; dyn != NULL && dyn->d_tag != DT_NULL; dyn++) {
    /* glibc has already added the load address to these in memory. */
    if (dyn->d_tag == DT_SYMTAB)
      symbols = (const void *) dyn->d_un.d_ptr;
    else if (dyn->d_tag == DT_STRTAB)
      strings = (const void *) dyn->d_un.d_ptr;
    else if (dyn->d_tag == DT_JMPREL)
      relocs = dyn->d_un.d_ptr;
    else if (dyn->d_tag == DT_PLTRELSZ)
      bytes = dyn->d_un.d_val;
    else if (dyn->d_tag == DT_PLTREL && dyn->d_un.d_val == DT_RELA)
      entry = sizeof (ElfW (Rela));
  }
  if (symbols == NULL || strings == NULL || relocs == 0)
    return 1;
  for (size_t at = 0; at + entry <= bytes; at += entry) {
    const ElfW (Rel) *reloc = (const void *) (relocs + at);     /* Rela starts the same way */
#if __ELF_NATIVE_CLASS == 64
    const char *name = strings + symbols[ELF64_R_SYM (reloc->r_info)].st_name;
#else
    const char *name = strings + symbols[ELF32_R_SYM (reloc->r_info)].st_name;
#endif

    for (int i = 0; i < SLOTS; i++)
      if (!strcmp (name, slot_names[i]))
        imports->slot[i] = (void **) (info->dlpi_addr + reloc->r_offset);
  }
  return 1;
}

int
lgsink_acmod_hook (int (*wanted) (void))
{
  Imports imports = { { NULL }, 0, 0 };
  size_t page = (size_t) sysconf (_SC_PAGESIZE);
  int hooked;

  g_mutex_lock (&lock);
  if (push_event == NULL && dl_iterate_phdr (find_imports, &imports) == 1
      && imports.slot[PUSH_EVENT] && imports.slot[EVENT_NAME] && imports.slot[SET_INT]) {
    void **slot = imports.slot[PUSH_EVENT];
    uintptr_t start = (uintptr_t) slot & ~(page - 1);

    if (!mprotect ((void *) start, page, PROT_READ | PROT_WRITE)) {
      hook_wanted = wanted;
      event_name = (EventName) *imports.slot[EVENT_NAME];
      set_int = (SetInt) *imports.slot[SET_INT];
      push_event = (PushEvent) *slot;
      __atomic_store_n (slot, (void *) hooked_push_event, __ATOMIC_RELEASE);
      if (start >= imports.relro && start < imports.relro_end)
        mprotect ((void *) start, page, PROT_READ);
    }
  }
  hooked = push_event != NULL;
  g_mutex_unlock (&lock);
  return hooked;
}
