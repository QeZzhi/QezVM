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

static size_t find_variable(const QezVM* vm, const char* name) {
    for (size_t i = 0; i < vm->variable_count; i++) {
        if (strcmp(vm->variables[i].name, name) == 0) return i;
    }
    return vm->variable_count;
}

static float as_float(QezValue value) {
    if (value.type == QEZ_VALUE_FLOAT) return value.data.float_value;
    if (value.type == QEZ_VALUE_LONG) return (float)value.data.long_value;
    if (value.type == QEZ_VALUE_BOOL) return (float)value.data.bool_value;
    return (float)value.data.int_value;
}

static double as_double(QezValue value) {
    if (value.type == QEZ_VALUE_DOUBLE) return value.data.double_value;
    if (value.type == QEZ_VALUE_FLOAT) return (double)value.data.float_value;
    if (value.type == QEZ_VALUE_LONG) return (double)value.data.long_value;
    if (value.type == QEZ_VALUE_BOOL) return (double)value.data.bool_value;
    return (double)value.data.int_value;
}

static int64_t as_long(QezValue value) {
    if (value.type == QEZ_VALUE_LONG) return value.data.long_value;
    if (value.type == QEZ_VALUE_BOOL) return (int64_t)value.data.bool_value;
    return (int64_t)value.data.int_value;
}

int qezvm_run(QezVM* vm, int verbose) {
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

            case OP_NEWLINE:
                putchar('\n');
                break;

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

            case OP_LOAD: {
                char* name = NULL;
                if (read_name(vm, &name) != 0) return -1;
                size_t index = find_variable(vm, name);
                free(name);
                if (index == vm->variable_count) {
                    if (verbose) printf("Error: Undefined variable\n");
                    return -1;
                }
                if (push(vm, vm->variables[index].value, verbose) != 0) return -1;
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
                        if (verbose) printf("Error: Too many variables\n");
                        return -1;
                    }
                    index = vm->variable_count++;
                    vm->variables[index].name = name;
                } else {
                    free(name);
                }
                vm->variables[index].value = value;
                break;
            }

            case OP_ADD: {
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on ADD\n"); return -1; }
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result;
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
                    result.data.int_value = a.data.int_value + b.data.int_value;
                }
                vm->stack[vm->sp++] = result;
                break;
            }

            case OP_SUB: {
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on SUB\n"); return -1; }
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result;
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
                    result.data.int_value = a.data.int_value - b.data.int_value;
                }
                vm->stack[vm->sp++] = result;
                break;
            }

            case OP_MUL: {
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on MUL\n"); return -1; }
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result;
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
                    result.data.int_value = a.data.int_value * b.data.int_value;
                }
                vm->stack[vm->sp++] = result;
                break;
            }

            case OP_DIV: {
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on DIV\n"); return -1; }
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result;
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
                    if (b.data.int_value == 0) { if (verbose) printf("Error: Division by zero\n"); return -1; }
                    result.type = QEZ_VALUE_INT;
                    result.data.int_value = a.data.int_value / b.data.int_value;
                }
                vm->stack[vm->sp++] = result;
                break;
            }

            case OP_PRINT: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on PRINT\n"); return -1; }
                QezValue value = vm->stack[--vm->sp];
                if (value.type == QEZ_VALUE_DOUBLE) printf("%.17g", value.data.double_value);
                else if (value.type == QEZ_VALUE_FLOAT) printf("%g", (double)value.data.float_value);
                else if (value.type == QEZ_VALUE_LONG) printf("%" PRId64, value.data.long_value);
                else printf("%d", value.data.int_value);
                break;
            }

            case OP_TO_FLOAT: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_FLOAT\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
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
                }
                break;
            }

            case OP_TO_DOUBLE: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_DOUBLE\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
                value->data.double_value = as_double(*value);
                value->type = QEZ_VALUE_DOUBLE;
                break;
            }

            case OP_TO_LONG: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_LONG\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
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
                }
                break;
            }

            case OP_TO_BOOL: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_BOOL\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
                int is_valid = 1;
                int32_t boolean = 0;
                if (value->type == QEZ_VALUE_INT) {
                    is_valid = value->data.int_value == 0 || value->data.int_value == 1;
                    boolean = value->data.int_value;
                } else if (value->type == QEZ_VALUE_LONG) {
                    is_valid = value->data.long_value == 0 || value->data.long_value == 1;
                    boolean = (int32_t)value->data.long_value;
                } else if (value->type == QEZ_VALUE_FLOAT) {
                    is_valid = value->data.float_value == 0.0f || value->data.float_value == 1.0f;
                    boolean = value->data.float_value == 1.0f;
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
    for (size_t i = 0; i < vm->variable_count; i++) {
        free(vm->variables[i].name);
        vm->variables[i].name = NULL;
    }
    vm->variable_count = 0;
}