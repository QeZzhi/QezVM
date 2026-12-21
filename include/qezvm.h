#ifndef QEZVM_H
#define QEZVM_H

#include <stdint.h>
#include <stddef.h>

#define QEZVM_MAGIC 0x515A564D // "QZVM"

typedef enum {
    QEZ_VALUE_INT,
    QEZ_VALUE_FLOAT,
    QEZ_VALUE_LONG,
    QEZ_VALUE_BOOL,
    QEZ_VALUE_DOUBLE,
    QEZ_VALUE_STRING,
    QEZ_VALUE_CHAR
} QezValueType;

typedef struct {
    QezValueType type;
    union {
        int32_t int_value;
        float float_value;
        int64_t long_value;
        int32_t bool_value;
        double double_value;
        char* string_value;
        uint8_t char_value;
    } data;
} QezValue;

typedef struct {
    char* name;
    QezValue value;
} QezVariable;

#define QEZVM_MAX_CALL_DEPTH 256 // Ограничивает глубину вызовов размером массива кадров.

typedef struct { // Сохраняет состояние одной активной функции.
    size_t return_ip; // Адрес инструкции, с которой продолжится вызывающий код.
    size_t stack_base; // Начало аргументов и результата этой активации на стеке.
    size_t local_base; // Начало переменных, принадлежащих кадру.
    uint32_t argument_count; // Число аргументов, переданных инструкцией CALL.
    int entered; // Показывает, что функция выполнила OP_ENTER.
    int left; // Показывает, что локальные данные уже освобождены через OP_LEAVE.
    int is_root; // Отличает точку входа main от обычного вызова.
} QezCallFrame; // Представляет один стековый кадр для рекурсии.

typedef struct {
    uint8_t* code;
    size_t code_size;
    size_t ip;
    QezValue stack[256];
    size_t sp;
    QezVariable variables[256];
    size_t variable_count;
    QezCallFrame frames[QEZVM_MAX_CALL_DEPTH]; // Хранит активные функции и их адреса возврата.
    size_t frame_count; // Число занятых элементов стека вызовов.
} QezVM;

void qezvm_init(QezVM* vm);

// Добавили параметр verbose
int qezvm_load_file(QezVM* vm, const char* filename, int verbose);
int qezvm_run(QezVM* vm, int verbose);
void qezvm_free(QezVM* vm);

#endif