/* apps/zip.h — встроенные утилиты ZIP32 для RamFS. */
#ifndef PROSHIVKAOS_ZIP_H
#define PROSHIVKAOS_ZIP_H

int zip_create(const char *archive, int item_count,
               const char *const *paths, const char *const *names,
               int recursive);
int unzip_extract(const char *archive, const char *destination,
                  int list_only, int overwrite);

#endif
