/* apps/installer.c — простой интерактивный установщик proshivkaOS на диск.
 * Работает во всех профилях (text, gui, touch) и на всех архитектурах (x86, x86_64, arm64).
 */
#include "app_api.h"
#include "ramfs.h"
#include "hal_blk.h"

static size_t inst_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static int inst_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

static void inst_print_u32(uint32_t v) {
    char buf[16];
    int i = 0;
    if (v == 0) { app_putc('0'); return; }
    while (v > 0 && i < (int)sizeof(buf)) {
        buf[i++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (i > 0) app_putc(buf[--i]);
}

static void inst_append(char *dst, size_t *pos, size_t max, const char *s) {
    while (*s && *pos + 1 < max) dst[(*pos)++] = *s++;
    dst[*pos] = '\0';
}

static int inst_write_file(const char *path, const char *content) {
    if (ramfs_touch(path) != 0 && !ramfs_lookup(path)) return -1;
    return ramfs_write(path, content, inst_strlen(content));
}

int install_app_main(int argc, char **argv) {
    int yes = 0;
    int force_format = 0;

    for (int i = 1; i < argc; i++) {
        if (inst_strcmp(argv[i], "-y") == 0 || inst_strcmp(argv[i], "--yes") == 0) {
            yes = 1;
        } else if (inst_strcmp(argv[i], "--format") == 0 || inst_strcmp(argv[i], "-f") == 0) {
            force_format = 1;
        } else if (inst_strcmp(argv[i], "-h") == 0 || inst_strcmp(argv[i], "--help") == 0) {
            app_print("использование: install [-y] [--format]\n");
            app_print("  -y, --yes     без подтверждения\n");
            app_print("  -f, --format  отформатировать диск заново (BFSP)\n");
            return 0;
        }
    }

    app_print("=== Установщик proshivkaOS ===\n");
    app_print("Платформа: ");
    app_print(app_arch_name());
    app_print(" | Версия: ");
    app_print(app_os_version());
    app_putc('\n');

    if (!hal_blk_init() || hal_blk_sectors() == 0) {
        app_print("Ошибка: диск не обнаружен (подключите disk.img или ATA/VirtIO диск).\n");
        return 1;
    }

    uint64_t sectors = hal_blk_sectors();
    uint32_t mb = (uint32_t)((sectors * HAL_BLK_SECTOR) / (1024u * 1024u));
    app_print("Диск: ");
    inst_print_u32(mb);
    app_print(" МиБ (");
    inst_print_u32((uint32_t)sectors);
    app_print(" секторов) | ФС: ");
    app_print(ramfs_persist_state_name());
    app_putc('\n');

    int st = ramfs_persist_state();
    int need_format = force_format ||
                      (st != RAMFS_PERSIST_MOUNTED && st != RAMFS_PERSIST_FORMATTED);

    if (!yes) {
        if (need_format)
            app_print("Диск будет отформатирован в BFSP. Продолжить? [y/N]: ");
        else
            app_print("Установить системные файлы на диск? [y/N]: ");

        char ch = app_getc();
        app_putc(ch);
        app_putc('\n');
        if (ch != 'y' && ch != 'Y') {
            app_print("Установка отменена.\n");
            return 0;
        }
    }

    if (need_format) {
        app_print("[1/3] Форматирование диска в BFSP...\n");
        uint8_t zero[HAL_BLK_SECTOR];
        for (size_t i = 0; i < sizeof(zero); i++) zero[i] = 0;
        if (hal_blk_write(0, 1, zero) != 0 || hal_blk_flush() != 0) {
            app_print("Ошибка: не удалось очистить сектор 0.\n");
            return 1;
        }
        ramfs_init();
        st = ramfs_persist_state();
        if (st != RAMFS_PERSIST_FORMATTED && st != RAMFS_PERSIST_MOUNTED) {
            app_print("Ошибка форматирования: ");
            app_print(ramfs_persist_state_name());
            app_putc('\n');
            return 1;
        }
    } else {
        app_print("[1/3] Диск уже отформатирован (");
        app_print(ramfs_persist_state_name());
        app_print(").\n");
    }

    app_print("[2/3] Создание системных каталогов...\n");
    ramfs_mkdir("/bin");
    ramfs_mkdir("/etc");
    ramfs_mkdir("/home");
    ramfs_mkdir("/scripts");
    ramfs_mkdir("/tmp");

    app_print("[3/3] Запись базовых файлов...\n");
    char osrel[256];
    size_t pos = 0;
    osrel[0] = '\0';
    inst_append(osrel, &pos, sizeof(osrel), "NAME=\"proshivkaOS\"\nVERSION=\"");
    inst_append(osrel, &pos, sizeof(osrel), app_os_version());
    inst_append(osrel, &pos, sizeof(osrel), "\"\nARCH=\"");
    inst_append(osrel, &pos, sizeof(osrel), app_arch_name());
    inst_append(osrel, &pos, sizeof(osrel), "\"\nCPU=\"");
    inst_append(osrel, &pos, sizeof(osrel), app_cpu_name());
    inst_append(osrel, &pos, sizeof(osrel), "\"\nBOARD=\"");
    inst_append(osrel, &pos, sizeof(osrel), app_board_name());
    inst_append(osrel, &pos, sizeof(osrel), "\"\n");

    int errs = 0;
    if (inst_write_file("/etc/os-release", osrel) != 0) errs++;
    if (inst_write_file("/etc/hostname", "proshivkaos\n") != 0) errs++;
    if (inst_write_file("/scripts/sysinfo.sh",
            "#!/bin/sh\n"
            "echo \"=== proshivkaOS ===\"\n"
            "cat /etc/os-release\n"
            "df\n") != 0) errs++;
    if (inst_write_file("/home/readme.txt",
            "Система установлена на диск (BFSP).\n"
            "Примеры: sh /scripts/sysinfo.sh, cmake, ninja, git, rm -f.\n") != 0) errs++;

    hal_blk_flush();

    if (errs > 0 || ramfs_persist_errors() > 0) {
        app_print("Установка завершена с ошибками записи.\n");
        return 1;
    }

    uint32_t free_b = 0, total_b = 0;
    ramfs_space(&free_b, &total_b);
    app_print("Установка успешно завершена!\n");
    app_print("Состояние ФС: ");
    app_print(ramfs_persist_state_name());
    if (total_b > 0) {
        app_print(" | Пул кластеров: ");
        inst_print_u32(free_b / 1024u);
        app_print(" / ");
        inst_print_u32(total_b / 1024u);
        app_print(" КиБ свободно");
    }
    app_putc('\n');
    return 0;
}
