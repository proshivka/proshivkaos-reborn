/* apps/poscc.h — встроенный компилятор C/C++ (подмножество C99/C11 и C++) и байткод-ВМ
 * для proshivkaOS.
 *
 * Позволяет прямо внутри ОС компилировать .c и .cpp/.cc/.cxx-программы из RamFS
 * в архитектурно-независимый байткод .pbin и исполнять их поверх apps/app_api.h.
 */
#ifndef PROSHIVKAOS_POSCC_H
#define PROSHIVKAOS_POSCC_H

/* Скомпилировать файл src_path (.c или .cpp/.cc/.cxx) в out_path (.pbin) в RamFS.
 * Возвращает 0 при успехе, -1 при ошибке (диагностика печатается в консоль). */
int poscc_compile_file(const char *src_path, const char *out_path);

/* Скомпилировать файл src_path в режиме C++ в out_path (.pbin) в RamFS. */
int poscxx_compile_file(const char *src_path, const char *out_path);

/* Исполнить скомпилированный файл pbin_path (.pbin) из RamFS.
 * Возвращает код возврата main()/app_main() или -1 при ошибке загрузки/ВМ. */
int poscc_exec_file(const char *pbin_path, int argc, char **argv);

/* Скомпилировать src_path в памяти и сразу выполнить без записи .pbin на диск. */
int poscc_compile_and_run(const char *src_path, int argc, char **argv);

/* Скомпилировать src_path в режиме C++ в памяти и сразу выполнить. */
int poscxx_compile_and_run(const char *src_path, int argc, char **argv);

/* Проверить, является ли файл в RamFS валидным образом .pbin. */
int poscc_is_pbin(const char *path);

#endif /* PROSHIVKAOS_POSCC_H */
