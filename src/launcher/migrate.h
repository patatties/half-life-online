#ifndef HLMOD_MIGRATE_H
#define HLMOD_MIGRATE_H
#include <wchar.h>

/* One-time migration into My Games (see migrate.c). Moves the old v0.1/v0.2
 * layout (<mygames>\game\) and, once, COPIES saves/config of an existing
 * Half-Life install (read-only there). Returns the number of files copied. */
int hl_migrate(const wchar_t *hl_dir, const wchar_t *mygames, int dry_run);

#endif
