/* apps/pkg.h — пакетный менеджер (pkg) для proshivkaOS.
 *
 * Формат пакета .ppkg (122-байтовый заголовок + полезная нагрузка):
 *   [0..3]   "PPKG"
 *   [4]      version (1)
 *   [5]      type (1 = исходник .c, 2 = байткод .pbin, 3 = x86_64 ELF)
 *   [6..37]  name[32]
 *   [38..53] version_str[16]
 *   [54..117] desc[64]
 *   [118..121] payload_len (uint32_t little-endian)
 *   [122..]  payload[payload_len]
 */
#ifndef PROSHIVKAOS_PKG_H
#define PROSHIVKAOS_PKG_H

#include <stdint.h>
#include <stddef.h>

#define PPKG_VERSION     1u
#define PPKG_TYPE_C      1u
#define PPKG_TYPE_PBIN   2u
#define PPKG_TYPE_ELF    3u
#define PPKG_HDR_SIZE    122u
/* Предел размера .ppkg (заголовок + payload). Установка потоковая, поэтому
 * лимит не связан с буфером в ОЗУ; фактический потолок — место в RamFS
 * (RAMFS_MAX_BIG_SIZE) и наличие постоянного диска для файлов > 16 КиБ. */
#define PPKG_MAX_SIZE    (64u * 1024u * 1024u)

#define PKG_DB_PATH      "/var/pkg.db"
#define PKG_REPO_PATH    "/var/pkg_repo.txt"

typedef int (*pkg_http_get_fn)(const char *host, uint16_t port, const char *path,
                               uint8_t *out_buf, size_t max_len, size_t *out_len);

/* Скачать ответ HTTP сразу в файл RamFS (потоково, без буфера на весь пакет).
 * Возвращает 0 и размер тела в *out_len; при ошибке частичный файл удаляется. */
typedef int (*pkg_http_download_fn)(const char *host, uint16_t port, const char *path,
                                    const char *dest_path, size_t max_len,
                                    size_t *out_len);

/* Подключить HTTP-бэкенд (вызывается в профилях с сетью). */
void pkg_set_http_get(pkg_http_get_fn fn);
void pkg_set_http_download(pkg_http_download_fn fn);
void pkg_backend_net_init(void);

/* Прямой запуск команды pkg <subcmd> [args...] (вывод через app_print). */
int pkg_cmd(int argc, char **argv);

/* Программный API для установки/удаления пакетов из RamFS. */
int pkg_install_file(const char *ppkg_path);
int pkg_remove(const char *name);

#endif /* PROSHIVKAOS_PKG_H */
