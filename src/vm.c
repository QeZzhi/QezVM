#include "../include/qezvm.h"
#include "../include/opcodes.h"
#include <stdio.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void qezvm_init(QezVM* vm) {
    vm->code = NULL;
    vm->code_size = 0;
    vm->ip = 0;
    vm->sp = 0;
    vm->variable_count = 0;
    vm->frame_count = 0; // Начинает новый экземпляр VM без активных вызовов.
}

static int read_u32(QezVM* vm, uint32_t* value) {
    if (vm->ip > vm->code_size || vm->code_size - vm->ip < 4) return -1;
    *value = (uint32_t)vm->code[vm->ip] |
             ((uint32_t)vm->code[vm->ip + 1] << 8) |
             ((uint32_t)vm->code[vm->ip + 2] << 16) |
             ((uint32_t)vm->code[vm->ip + 3] << 24);
    vm->ip += 4;
    return 0;
}

static int read_name(QezVM* vm, char** name) {
    uint32_t length;
    if (read_u32(vm, &length) != 0 ||
        vm->ip > vm->code_size || (size_t)length > vm->code_size - vm->ip) {
        return -1;
    }

    char* result = malloc((size_t)length + 1);
    if (!result) return -1;
    memcpy(result, vm->code + vm->ip, length);
    result[length] = '\0';
    vm->ip += length;
    *name = result;
    return 0;
}

static int push(QezVM* vm, QezValue value, int verbose) {
    if (vm->sp >= 256) {
        if (verbose) printf("Error: Stack overflow\n");
        return -1;
    }
    vm->stack[vm->sp++] = value;
    return 0;
}

static void free_value(QezValue* value) {
    if (value->type == QEZ_VALUE_STRING) {
        free(value->data.string_value);
        value->data.string_value = NULL;
    }
}

static int copy_value(QezValue source, QezValue* copy) {
    *copy = source;
    if (source.type == QEZ_VALUE_STRING) {
        if (!source.data.string_value) return -1;
        size_t length = strlen(source.data.string_value);
        copy->data.string_value = malloc(length + 1);
        if (!copy->data.string_value) return -1;
        memcpy(copy->data.string_value, source.data.string_value, length + 1);
    }
    return 0;
}

static int is_numeric(QezValue value) {
    return value.type == QEZ_VALUE_INT ||
           value.type == QEZ_VALUE_FLOAT ||
           value.type == QEZ_VALUE_LONG ||
           value.type == QEZ_VALUE_BOOL ||
           value.type == QEZ_VALUE_DOUBLE ||
           value.type == QEZ_VALUE_CHAR;
}

static int32_t as_int32(QezValue value) {
    if (value.type == QEZ_VALUE_BOOL) return value.data.bool_value;
    if (value.type == QEZ_VALUE_CHAR) return value.data.char_value;
    return value.data.int_value;
}

static size_t find_variable(const QezVM* vm, const char* name) {
    if (vm->frame_count == 0) return vm->variable_count; // Не ищет локальные значения при отсутствии кадра.
    const QezCallFrame* frame = &vm->frames[vm->frame_count - 1]; // Ограничивает поиск текущей активацией.
    if (!frame->entered) return vm->variable_count; // Не открывает локальную область до OP_ENTER.
    for (size_t i = vm->variable_count; i > frame->local_base; i--) { // Ищет только переменные текущего кадра.
        if (strcmp(vm->variables[i - 1].name, name) == 0) return i - 1; // Возвращает ближайшее совпадение.
    } // Завершает поиск от конца массива.
    return vm->variable_count; // Использует размер массива как признак отсутствия имени.
}

static float as_float(QezValue value) {
    if (value.type == QEZ_VALUE_CHAR) return (float)value.data.char_value;
    if (value.type == QEZ_VALUE_FLOAT) return value.data.float_value;
    if (value.type == QEZ_VALUE_LONG) return (float)value.data.long_value;
    if (value.type == QEZ_VALUE_BOOL) return (float)value.data.bool_value;
    return (float)value.data.int_value;
}

static double as_double(QezValue value) {
    if (value.type == QEZ_VALUE_CHAR) return (double)value.data.char_value;
    if (value.type == QEZ_VALUE_DOUBLE) return value.data.double_value;
    if (value.type == QEZ_VALUE_FLOAT) return (double)value.data.float_value;
    if (value.type == QEZ_VALUE_LONG) return (double)value.data.long_value;
    if (value.type == QEZ_VALUE_BOOL) return (double)value.data.bool_value;
    return (double)value.data.int_value;
}

static long double as_long_double(QezValue value) {
    if (value.type == QEZ_VALUE_CHAR) return (long double)value.data.char_value;
    if (value.type == QEZ_VALUE_DOUBLE) return (long double)value.data.double_value;
    if (value.type == QEZ_VALUE_FLOAT) return (long double)value.data.float_value;
    if (value.type == QEZ_VALUE_LONG) return (long double)value.data.long_value;
    if (value.type == QEZ_VALUE_BOOL) return (long double)value.data.bool_value;
    return (long double)value.data.int_value;
}

static int is_truthy(QezValue value) {
    switch (value.type) {
        case QEZ_VALUE_STRING: return value.data.string_value && value.data.string_value[0] != '\0';
        case QEZ_VALUE_CHAR: return value.data.char_value != 0;
        case QEZ_VALUE_DOUBLE: return value.data.double_value != 0.0;
        case QEZ_VALUE_FLOAT: return value.data.float_value != 0.0f;
        case QEZ_VALUE_LONG: return value.data.long_value != 0;
        case QEZ_VALUE_BOOL: return value.data.bool_value != 0;
        case QEZ_VALUE_INT: return value.data.int_value != 0;
    }
    return 0;
}

static int64_t as_long(QezValue value) {
    if (value.type == QEZ_VALUE_CHAR) return (int64_t)value.data.char_value;
    if (value.type == QEZ_VALUE_LONG) return value.data.long_value;
    if (value.type == QEZ_VALUE_BOOL) return (int64_t)value.data.bool_value;
    return (int64_t)value.data.int_value;
}

int qezvm_run(QezVM* vm, int verbose) {
    vm->frame_count = 1; // Создаёт корневой кадр, чтобы локальные main были видны VM.
    vm->frames[0] = (QezCallFrame){ // Инициализирует состояние точки входа без инструкции CALL.
        .return_ip = vm->code_size, // Задаёт конец кода как адрес возврата для main.
        .stack_base = 0, // Начинает стек операндов с нулевой позиции.
        .local_base = 0, // Относит все переменные main к корневому кадру.
        .argument_count = 0, // У main нет передаваемых аргументов.
        .entered = 1, // Считает корневую функцию уже вошедшей без OP_ENTER.
        .left = 0, // Помечает локальную область как ещё активную.
        .is_root = 1 // Позволяет RET main вернуть код завершения процесса.
    }; // Завершает инициализацию корневого кадра.
    while (vm->ip < vm->code_size) {
        // Читаем 1 байт (опкод)
        uint8_t op = vm->code[vm->ip++];
        
        switch (op) {
            case OP_HALT:
                // Выводим сообщение только если включена отладка
                if (verbose) printf("VM Halted.\n");
                return 0;

            case OP_EXIT: {
                uint32_t bits;
                if (read_u32(vm, &bits) != 0) {
                    if (verbose) printf("Error: Unexpected end of bytecode in EXIT\n");
                    return -1;
                }
                return (int32_t)bits;
            }

            case OP_RET: { // Завершает текущую функцию или превращает результат main в код выхода.
                if (vm->frame_count == 0) { // Проверяет, что возврат относится к активному вызову.
                    if (verbose) printf("Error: RET without a call frame\n"); // Объясняет отсутствие кадра в режиме отладки.
                    return -1; // Останавливает VM при некорректном байткоде.
                } // Завершает проверку наличия кадра.
                QezCallFrame frame = vm->frames[vm->frame_count - 1]; // Копирует состояние кадра до его удаления.
                int legacy_main_return = frame.is_root && !frame.left; // Сохраняет поддержку старого RET из main без LEAVE.
                if (!legacy_main_return && (!frame.entered || !frame.left)) { // Требует завершить кадр до возврата.
                    if (verbose) printf("Error: RET outside a completed function frame\n"); // Объясняет неверный порядок инструкций.
                    return -1; // Не продолжает выполнение незавершённого кадра.
                } // Завершает проверку состояния кадра.
                if (vm->sp < frame.stack_base || // Проверяет, что стек не ушёл ниже границы вызова.
                    vm->sp - frame.stack_base > 1) { // Разрешает не более одного возвращаемого значения.
                    if (verbose) printf("Error: Unbalanced operand stack on RET\n"); // Объясняет нарушение баланса стека.
                    return -1; // Останавливает выполнение некорректной функции.
                } // Завершает проверку стека операндов.
                int has_value = vm->sp > frame.stack_base; // Определяет, оставила ли функция результат.
                QezValue value; // Временно хранит возвращаемое значение перед очисткой кадра.
                if (has_value) value = vm->stack[--vm->sp]; // Снимает результат, сохраняя владение им.

                if (frame.is_root) { // Обрабатывает main как код завершения процесса.
                    if (!has_value || !is_numeric(value)) { // Требует числовой результат точки входа.
                        if (has_value) free_value(&value); // Освобождает значение неподходящего типа.
                        if (verbose) printf("Error: main must return a numeric value\n"); // Сообщает о неверном результате main.
                        return -1; // Возвращает ошибку исполнения.
                    } // Завершает проверку результата main.
                    long double result = as_long_double(value); // Преобразует результат к общему числовому виду.
                    free_value(&value); // Освобождает значение после преобразования.
                    if (!isfinite(result) || result < (long double)INT32_MIN || // Проверяет конечность и нижнюю границу int32.
                        result >= (long double)INT32_MAX + 1.0L) { // Проверяет верхнюю границу без переполнения.
                        if (verbose) printf("Error: RET value is outside the 32-bit integer range\n"); // Объясняет недопустимый код выхода.
                        return -1; // Не преобразует значение вне диапазона.
                    } // Завершает проверку диапазона кода выхода.
                    return (int32_t)result; // Возвращает значение main как код завершения.
                } // Завершает обработку корневой функции.

                vm->sp = frame.stack_base; // Удаляет аргументы и временные значения текущей функции.
                vm->variable_count = frame.local_base; // Освобождает область локальных переменных кадра.
                vm->frame_count--; // Удаляет завершённый кадр из стека вызовов.
                vm->ip = frame.return_ip; // Возобновляет выполнение после инструкции CALL.
                if (has_value && push(vm, value, verbose) != 0) { // Передаёт результат вызывающему коду.
                    free_value(&value); // Освобождает результат, если стек не принял его.
                    return -1; // Сообщает о невозможности вернуть значение.
                } // Завершает передачу результата.
                break; // Продолжает выполнение вызывающей функции.
            } // Завершает обработку OP_RET.

            case OP_NEWLINE:
                putchar('\n');
                break;

            case OP_POP: {
                if (vm->sp == 0) {
                    if (verbose) printf("Error: Stack underflow on POP\n");
                    return -1;
                }
                QezValue value = vm->stack[--vm->sp];
                free_value(&value);
                break;
            }

            case OP_JUMP: {
                uint32_t target;
                if (read_u32(vm, &target) != 0 || target > vm->code_size) {
                    if (verbose) printf("Error: Invalid JUMP target\n");
                    return -1;
                }
                vm->ip = target;
                break;
            }

            case OP_JUMP_IF_FALSE: {
                uint32_t target;
                if (read_u32(vm, &target) != 0 || target > vm->code_size ||
                    vm->sp < 1) {
                    if (verbose) printf("Error: Invalid JUMP_IF_FALSE instruction\n");
                    return -1;
                }
                QezValue condition = vm->stack[--vm->sp];
                int truthy = is_truthy(condition);
                free_value(&condition);
                if (!truthy) vm->ip = target;
                break;
            }

            case OP_CALL: { // Сохраняет текущую точку и передаёт управление вызываемой функции.
                uint32_t target; // Получает байтовый адрес тела функции.
                uint32_t argument_count; // Получает число аргументов, закодированное после адреса.
                if (read_u32(vm, &target) != 0 || // Проверяет, что в байткоде присутствует адрес.
                    read_u32(vm, &argument_count) != 0 || // Проверяет, что присутствует число параметров.
                    target >= vm->code_size || // Не допускает переход за пределы программы.
                    argument_count > vm->sp || // Проверяет наличие всех аргументов на стеке.
                    vm->frame_count >= QEZVM_MAX_CALL_DEPTH) { // Защищает массив от переполнения при рекурсии.
                    if (verbose) printf("Error: Invalid CALL instruction or call depth exceeded\n"); // Объясняет ошибку вызова.
                    return -1; // Останавливает выполнение некорректного байткода.
                } // Завершает проверку инструкции CALL.
                vm->frames[vm->frame_count++] = (QezCallFrame){ // Создаёт кадр новой активации функции.
                    .return_ip = vm->ip, // Запоминает инструкцию после операндов CALL.
                    .stack_base = vm->sp - argument_count, // Отмечает начало аргументов этой функции.
                    .local_base = vm->variable_count, // Сохраняет границу локальных переменных вызывающего.
                    .argument_count = argument_count, // Сохраняет число аргументов для валидации кадра.
                    .entered = 0, // Ждёт OP_ENTER перед доступом к локальным переменным.
                    .left = 0, // Помечает новый кадр как ещё не освобождённый.
                    .is_root = 0 // Отличает обычную функцию от корневого main.
                }; // Завершает создание кадра вызова.
                vm->ip = target; // Переносит счётчик команд в начало вызываемой функции.
                break; // Продолжает цикл исполнения уже по новому адресу.
            } // Завершает обработку OP_CALL.

            case OP_ENTER: { // Активирует локальную область новой функции.
                if (vm->frame_count == 0 || // Требует активный кадр вызова.
                    vm->frames[vm->frame_count - 1].entered) { // Не допускает повторно входить в один кадр.
                    if (verbose) printf("Error: Invalid ENTER instruction\n"); // Сообщает о неверном порядке инструкций.
                    return -1; // Останавливает VM при некорректном байткоде.
                } // Завершает проверку перед входом в кадр.
                QezCallFrame* frame = &vm->frames[vm->frame_count - 1]; // Получает кадр текущей функции.
                frame->local_base = vm->variable_count; // Отделяет локальные переменные от переменных вызывающего.
                frame->entered = 1; // Разрешает поиск и создание локальных переменных кадра.
                break; // Продолжает выполнение тела функции.
            } // Завершает обработку OP_ENTER.

            case OP_LEAVE: { // Освобождает все переменные текущей функции перед возвратом.
                if (vm->frame_count == 0) { // Проверяет, что существует кадр для закрытия.
                    if (verbose) printf("Error: LEAVE without a call frame\n"); // Объясняет отсутствие кадра.
                    return -1; // Останавливает некорректное выполнение.
                } // Завершает проверку наличия кадра.
                QezCallFrame* frame = &vm->frames[vm->frame_count - 1]; // Получает кадр текущей функции.
                if (!frame->entered || frame->left) { // Проверяет, что кадр активен и ещё не закрыт.
                    if (verbose) printf("Error: Invalid LEAVE instruction\n"); // Сообщает о нарушенном порядке.
                    return -1; // Не освобождает память повторно.
                } // Завершает проверку состояния кадра.
                while (vm->variable_count > frame->local_base) { // Удаляет только переменные текущего кадра.
                    size_t index = --vm->variable_count; // Снимает очередную переменную с конца массива.
                    free(vm->variables[index].name); // Освобождает имя локальной переменной.
                    vm->variables[index].name = NULL; // Помечает слот свободным для безопасной очистки.
                    free_value(&vm->variables[index].value); // Освобождает хранимое значение, включая строку.
                } // Завершает очистку локальных переменных.
                frame->left = 1; // Помечает кадр закрытым для последующего OP_RET.
                break; // Продолжает выполнение до инструкции возврата.
            } // Завершает обработку OP_LEAVE.

            case OP_PUSH: {
                uint32_t bits;
                if (read_u32(vm, &bits) != 0) {
                    if (verbose) printf("Error: Unexpected end of bytecode in PUSH\n");
                    return -1;
                }
                QezValue value = { .type = QEZ_VALUE_INT, .data.int_value = (int32_t)bits };
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_PUSH_FLOAT: {
                uint32_t bits;
                if (read_u32(vm, &bits) != 0) {
                    if (verbose) printf("Error: Unexpected end of bytecode in PUSH_FLOAT\n");
                    return -1;
                }
                QezValue value = { .type = QEZ_VALUE_FLOAT };
                memcpy(&value.data.float_value, &bits, sizeof(bits));
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_PUSH_DOUBLE: {
                if (vm->ip > vm->code_size || vm->code_size - vm->ip < 8) {
                    if (verbose) printf("Error: Unexpected end of bytecode in PUSH_DOUBLE\n");
                    return -1;
                }
                uint64_t bits = 0;
                for (unsigned int i = 0; i < 8; i++) {
                    bits |= (uint64_t)vm->code[vm->ip + i] << (i * 8);
                }
                vm->ip += 8;
                QezValue value = { .type = QEZ_VALUE_DOUBLE };
                memcpy(&value.data.double_value, &bits, sizeof(bits));
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_PUSH_LONG: {
                if (vm->ip > vm->code_size || vm->code_size - vm->ip < 8) {
                    if (verbose) printf("Error: Unexpected end of bytecode in PUSH_LONG\n");
                    return -1;
                }
                uint64_t bits = 0;
                for (unsigned int i = 0; i < 8; i++) {
                    bits |= (uint64_t)vm->code[vm->ip + i] << (i * 8);
                }
                vm->ip += 8;
                QezValue value = { .type = QEZ_VALUE_LONG };
                memcpy(&value.data.long_value, &bits, sizeof(bits));
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_PUSH_BOOL: {
                if (vm->ip >= vm->code_size || vm->code[vm->ip] > 1) {
                    if (verbose) printf("Error: Invalid boolean value\n");
                    return -1;
                }
                QezValue value = {
                    .type = QEZ_VALUE_BOOL,
                    .data.bool_value = vm->code[vm->ip++]
                };
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_PUSH_STRING: {
                char* string = NULL;
                if (read_name(vm, &string) != 0) {
                    if (verbose) printf("Error: Invalid PUSH_STRING instruction\n");
                    return -1;
                }
                QezValue value = {
                    .type = QEZ_VALUE_STRING,
                    .data.string_value = string
                };
                if (push(vm, value, verbose) != 0) {
                    free_value(&value);
                    return -1;
                }
                break;
            }

            case OP_PUSH_CHAR: {
                if (vm->ip >= vm->code_size || vm->code[vm->ip] > 0x7f) {
                    if (verbose) printf("Error: Invalid PUSH_CHAR instruction\n");
                    return -1;
                }
                QezValue value = {
                    .type = QEZ_VALUE_CHAR,
                    .data.char_value = vm->code[vm->ip++]
                };
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_LOAD: {
                char* name = NULL;
                if (read_name(vm, &name) != 0) return -1;
                size_t index = find_variable(vm, name);
                free(name);
                if (index == vm->variable_count) {
                    if (verbose) printf("Error: Undefined variable\n");
                    return -1;
                }
                QezValue value;
                if (copy_value(vm->variables[index].value, &value) != 0) {
                    if (verbose) printf("Error: Could not copy variable value\n");
                    return -1;
                }
                if (push(vm, value, verbose) != 0) {
                    free_value(&value);
                    return -1;
                }
                break;
            }

            case OP_STORE: {
                char* name = NULL;
                if (read_name(vm, &name) != 0 || vm->sp == 0) {
                    free(name);
                    if (verbose) printf("Error: Invalid STORE instruction\n");
                    return -1;
                }
                QezValue value = vm->stack[--vm->sp];
                size_t index = find_variable(vm, name);
                if (index == vm->variable_count) {
                    if (vm->variable_count >= 256) {
                        free(name);
                        free_value(&value);
                        if (verbose) printf("Error: Too many variables\n");
                        return -1;
                    }
                    index = vm->variable_count++;
                    vm->variables[index].name = name;
                } else {
                    free(name);
                    free_value(&vm->variables[index].value);
                }
                vm->variables[index].value = value;
                break;
            }

            case OP_ADD: {
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on ADD\n"); return -1; }
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result;
                if (!is_numeric(a) || !is_numeric(b)) {
                    free_value(&a);
                    free_value(&b);
                    if (verbose) printf("Error: ADD requires numeric values\n");
                    return -1;
                }
                if (a.type == QEZ_VALUE_DOUBLE || b.type == QEZ_VALUE_DOUBLE) {
                    result.type = QEZ_VALUE_DOUBLE;
                    result.data.double_value = as_double(a) + as_double(b);
                } else if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) {
                    result.type = QEZ_VALUE_FLOAT;
                    result.data.float_value = as_float(a) + as_float(b);
                } else if (a.type == QEZ_VALUE_LONG || b.type == QEZ_VALUE_LONG) {
                    result.type = QEZ_VALUE_LONG;
                    result.data.long_value = as_long(a) + as_long(b);
                } else {
                    result.type = QEZ_VALUE_INT;
                    result.data.int_value = as_int32(a) + as_int32(b);
                }
                vm->stack[vm->sp++] = result;
                break;
            }

            case OP_SUB: {
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on SUB\n"); return -1; }
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result;
                if (!is_numeric(a) || !is_numeric(b)) {
                    free_value(&a);
                    free_value(&b);
                    if (verbose) printf("Error: SUB requires numeric values\n");
                    return -1;
                }
                if (a.type == QEZ_VALUE_DOUBLE || b.type == QEZ_VALUE_DOUBLE) {
                    result.type = QEZ_VALUE_DOUBLE;
                    result.data.double_value = as_double(a) - as_double(b);
                } else if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) {
                    result.type = QEZ_VALUE_FLOAT;
                    result.data.float_value = as_float(a) - as_float(b);
                } else if (a.type == QEZ_VALUE_LONG || b.type == QEZ_VALUE_LONG) {
                    result.type = QEZ_VALUE_LONG;
                    result.data.long_value = as_long(a) - as_long(b);
                } else {
                    result.type = QEZ_VALUE_INT;
                    result.data.int_value = as_int32(a) - as_int32(b);
                }
                vm->stack[vm->sp++] = result;
                break;
            }

            case OP_MUL: {
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on MUL\n"); return -1; }
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result;
                if (!is_numeric(a) || !is_numeric(b)) {
                    free_value(&a);
                    free_value(&b);
                    if (verbose) printf("Error: MUL requires numeric values\n");
                    return -1;
                }
                if (a.type == QEZ_VALUE_DOUBLE || b.type == QEZ_VALUE_DOUBLE) {
                    result.type = QEZ_VALUE_DOUBLE;
                    result.data.double_value = as_double(a) * as_double(b);
                } else if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) {
                    result.type = QEZ_VALUE_FLOAT;
                    result.data.float_value = as_float(a) * as_float(b);
                } else if (a.type == QEZ_VALUE_LONG || b.type == QEZ_VALUE_LONG) {
                    result.type = QEZ_VALUE_LONG;
                    result.data.long_value = as_long(a) * as_long(b);
                } else {
                    result.type = QEZ_VALUE_INT;
                    result.data.int_value = as_int32(a) * as_int32(b);
                }
                vm->stack[vm->sp++] = result;
                break;
            }

            case OP_DIV: {
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on DIV\n"); return -1; }
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result;
                if (!is_numeric(a) || !is_numeric(b)) {
                    free_value(&a);
                    free_value(&b);
                    if (verbose) printf("Error: DIV requires numeric values\n");
                    return -1;
                }
                if (a.type == QEZ_VALUE_DOUBLE || b.type == QEZ_VALUE_DOUBLE) {
                    if (as_double(b) == 0.0) { if (verbose) printf("Error: Division by zero\n"); return -1; }
                    result.type = QEZ_VALUE_DOUBLE;
                    result.data.double_value = as_double(a) / as_double(b);
                } else if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) {
                    result.type = QEZ_VALUE_FLOAT;
                    result.data.float_value = as_float(a) / as_float(b);
                } else if (a.type == QEZ_VALUE_LONG || b.type == QEZ_VALUE_LONG) {
                    if (as_long(b) == 0) { if (verbose) printf("Error: Division by zero\n"); return -1; }
                    result.type = QEZ_VALUE_LONG;
                    result.data.long_value = as_long(a) / as_long(b);
                } else {
                    if (as_int32(b) == 0) {
                        if (verbose) printf("Error: Division by zero\n");
                        return -1;
                    }
                    result.type = QEZ_VALUE_INT;
                    result.data.int_value = as_int32(a) / as_int32(b);
                }
                vm->stack[vm->sp++] = result;
                break;
            }

            case OP_EQ:
            case OP_NE:
            case OP_GT:
            case OP_GE:
            case OP_LT:
            case OP_LE: {
                if (vm->sp < 2) {
                    if (verbose) printf("Error: Stack underflow on comparison\n");
                    return -1;
                }
                QezValue right = vm->stack[--vm->sp];
                QezValue left = vm->stack[--vm->sp];
                int result;
                if (left.type == QEZ_VALUE_STRING || right.type == QEZ_VALUE_STRING) {
                    if ((op != OP_EQ && op != OP_NE) ||
                        left.type != QEZ_VALUE_STRING ||
                        right.type != QEZ_VALUE_STRING) {
                        free_value(&left);
                        free_value(&right);
                        if (verbose) printf("Error: String values only support equality comparison\n");
                        return -1;
                    }
                    int comparison = strcmp(left.data.string_value, right.data.string_value);
                    result = op == OP_EQ ? comparison == 0 : comparison != 0;
                } else if (is_numeric(left) && is_numeric(right)) {
                    long double lhs = as_long_double(left);
                    long double rhs = as_long_double(right);
                    switch (op) {
                        case OP_EQ: result = lhs == rhs; break;
                        case OP_NE: result = lhs != rhs; break;
                        case OP_GT: result = lhs > rhs; break;
                        case OP_GE: result = lhs >= rhs; break;
                        case OP_LT: result = lhs < rhs; break;
                        default: result = lhs <= rhs; break;
                    }
                } else {
                    free_value(&left);
                    free_value(&right);
                    if (verbose) printf("Error: Comparison requires compatible values\n");
                    return -1;
                }
                free_value(&left);
                free_value(&right);
                QezValue value = {
                    .type = QEZ_VALUE_BOOL,
                    .data.bool_value = result
                };
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_AND:
            case OP_OR: {
                if (vm->sp < 2) {
                    if (verbose) printf("Error: Stack underflow on logical operation\n");
                    return -1;
                }
                QezValue right = vm->stack[--vm->sp];
                QezValue left = vm->stack[--vm->sp];
                int left_truthy = is_truthy(left);
                int right_truthy = is_truthy(right);
                free_value(&left);
                free_value(&right);
                QezValue value = {
                    .type = QEZ_VALUE_BOOL,
                    .data.bool_value = op == OP_AND
                        ? left_truthy && right_truthy
                        : left_truthy || right_truthy
                };
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_NOT: {
                if (vm->sp < 1) {
                    if (verbose) printf("Error: Stack underflow on NOT\n");
                    return -1;
                }
                QezValue operand = vm->stack[--vm->sp];
                int result = !is_truthy(operand);
                free_value(&operand);
                QezValue value = {
                    .type = QEZ_VALUE_BOOL,
                    .data.bool_value = result
                };
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_NEG: {
                if (vm->sp < 1) {
                    if (verbose) printf("Error: Stack underflow on NEG\n");
                    return -1;
                }
                QezValue operand = vm->stack[--vm->sp];
                if (!is_numeric(operand)) {
                    free_value(&operand);
                    if (verbose) printf("Error: NEG requires a numeric value\n");
                    return -1;
                }
                QezValue value;
                if (operand.type == QEZ_VALUE_DOUBLE) {
                    value.type = QEZ_VALUE_DOUBLE;
                    value.data.double_value = -operand.data.double_value;
                } else if (operand.type == QEZ_VALUE_FLOAT) {
                    value.type = QEZ_VALUE_FLOAT;
                    value.data.float_value = -operand.data.float_value;
                } else if (operand.type == QEZ_VALUE_LONG) {
                    if (operand.data.long_value == INT64_MIN) {
                        free_value(&operand);
                        if (verbose) printf("Error: NEG integer overflow\n");
                        return -1;
                    }
                    value.type = QEZ_VALUE_LONG;
                    value.data.long_value = -operand.data.long_value;
                } else {
                    int32_t integer = as_int32(operand);
                    if (integer == INT32_MIN) {
                        free_value(&operand);
                        if (verbose) printf("Error: NEG integer overflow\n");
                        return -1;
                    }
                    value.type = QEZ_VALUE_INT;
                    value.data.int_value = -integer;
                }
                free_value(&operand);
                if (push(vm, value, verbose) != 0) return -1;
                break;
            }

            case OP_PRINT: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on PRINT\n"); return -1; }
                QezValue value = vm->stack[--vm->sp];
                if (value.type == QEZ_VALUE_STRING) {
                    if (value.data.string_value) fputs(value.data.string_value, stdout);
                } else if (value.type == QEZ_VALUE_CHAR) putchar(value.data.char_value);
                else if (value.type == QEZ_VALUE_DOUBLE) printf("%.17g", value.data.double_value);
                else if (value.type == QEZ_VALUE_FLOAT) printf("%g", (double)value.data.float_value);
                else if (value.type == QEZ_VALUE_LONG) printf("%" PRId64, value.data.long_value);
                else if (value.type == QEZ_VALUE_BOOL) printf("%d", value.data.bool_value);
                else if (value.type == QEZ_VALUE_INT) printf("%d", value.data.int_value);
                else {
                    free_value(&value);
                    if (verbose) printf("Error: Unsupported value type in PRINT\n");
                    return -1;
                }
                free_value(&value);
                break;
            }

            case OP_TO_FLOAT: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_FLOAT\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
                if (!is_numeric(*value)) {
                    if (verbose) printf("Error: TO_FLOAT requires a numeric value\n");
                    return -1;
                }
                if (value->type == QEZ_VALUE_INT) {
                    value->data.float_value = (float)value->data.int_value;
                    value->type = QEZ_VALUE_FLOAT;
                } else if (value->type == QEZ_VALUE_LONG) {
                    value->data.float_value = (float)value->data.long_value;
                    value->type = QEZ_VALUE_FLOAT;
                } else if (value->type == QEZ_VALUE_BOOL) {
                    value->data.float_value = (float)value->data.bool_value;
                    value->type = QEZ_VALUE_FLOAT;
                } else if (value->type == QEZ_VALUE_DOUBLE) {
                    value->data.float_value = (float)value->data.double_value;
                    value->type = QEZ_VALUE_FLOAT;
                } else if (value->type == QEZ_VALUE_CHAR) {
                    value->data.float_value = (float)value->data.char_value;
                    value->type = QEZ_VALUE_FLOAT;
                }
                break;
            }

            case OP_TO_DOUBLE: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_DOUBLE\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
                if (!is_numeric(*value)) {
                    if (verbose) printf("Error: TO_DOUBLE requires a numeric value\n");
                    return -1;
                }
                value->data.double_value = as_double(*value);
                value->type = QEZ_VALUE_DOUBLE;
                break;
            }

            case OP_TO_LONG: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_LONG\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
                if (!is_numeric(*value)) {
                    if (verbose) printf("Error: TO_LONG requires a numeric value\n");
                    return -1;
                }
                if (value->type == QEZ_VALUE_FLOAT) {
                    long double number = value->data.float_value;
                    if (!isfinite((double)number) ||
                        number < (long double)INT64_MIN ||
                        number >= 9223372036854775808.0L) {
                        if (verbose) printf("Error: Float value is out of range for long\n");
                        return -1;
                    }
                    value->data.long_value = (int64_t)number;
                    value->type = QEZ_VALUE_LONG;
                } else if (value->type == QEZ_VALUE_INT) {
                    value->data.long_value = value->data.int_value;
                    value->type = QEZ_VALUE_LONG;
                } else if (value->type == QEZ_VALUE_BOOL) {
                    value->data.long_value = value->data.bool_value;
                    value->type = QEZ_VALUE_LONG;
                } else if (value->type == QEZ_VALUE_CHAR) {
                    value->data.long_value = value->data.char_value;
                    value->type = QEZ_VALUE_LONG;
                }
                break;
            }

            case OP_TO_BOOL: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_BOOL\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
                int is_valid = 1;
                int32_t boolean = 0;
                if (!is_numeric(*value)) {
                    if (verbose) printf("Error: TO_BOOL requires a numeric value\n");
                    return -1;
                }
                if (value->type == QEZ_VALUE_INT) {
                    is_valid = value->data.int_value == 0 || value->data.int_value == 1;
                    boolean = value->data.int_value;
                } else if (value->type == QEZ_VALUE_LONG) {
                    is_valid = value->data.long_value == 0 || value->data.long_value == 1;
                    boolean = (int32_t)value->data.long_value;
                } else if (value->type == QEZ_VALUE_FLOAT) {
                    is_valid = value->data.float_value == 0.0f || value->data.float_value == 1.0f;
                    boolean = value->data.float_value == 1.0f;
                } else if (value->type == QEZ_VALUE_DOUBLE) {
                    is_valid = value->data.double_value == 0.0 || value->data.double_value == 1.0;
                    boolean = value->data.double_value == 1.0;
                } else if (value->type == QEZ_VALUE_CHAR) {
                    is_valid = value->data.char_value == 0 || value->data.char_value == 1;
                    boolean = value->data.char_value;
                } else {
                    boolean = value->data.bool_value;
                }
                if (!is_valid) {
                    if (verbose) printf("Error: bool must be initialized with true, false, 1, or 0\n");
                    return -1;
                }
                value->type = QEZ_VALUE_BOOL;
                value->data.bool_value = boolean;
                break;
            }

            case OP_PRINT_STR: {
                uint32_t len;
                if (read_u32(vm, &len) != 0 ||
                    vm->ip > vm->code_size || (size_t)len > vm->code_size - vm->ip) return -1;
                for (uint32_t i = 0; i < len; i++) {
                    printf("%c", vm->code[vm->ip + i]);
                }
                vm->ip += len; 
                break;
            }

            default:
                if (verbose) printf("Error: Unknown opcode 0x%02X at IP %zu\n", op, vm->ip - 1);
                return -1;
        }
    }
    return 0;
}

void qezvm_free(QezVM* vm) {
    if (vm->code) {
        free(vm->code);
        vm->code = NULL;
    }
    for (size_t i = 0; i < vm->sp; i++) {
        free_value(&vm->stack[i]);
    }
    vm->sp = 0;
    for (size_t i = 0; i < vm->variable_count; i++) {
        free(vm->variables[i].name);
        vm->variables[i].name = NULL;
        free_value(&vm->variables[i].value);
    }
    vm->variable_count = 0;
}