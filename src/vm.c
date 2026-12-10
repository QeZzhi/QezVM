#include "../include/qezvm.h"
#include "../include/opcodes.h"
#include <stdio.h>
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
    return value.type == QEZ_VALUE_FLOAT
        ? value.data.float_value
        : (float)value.data.int_value;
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
                if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) {
                    result.type = QEZ_VALUE_FLOAT;
                    result.data.float_value = as_float(a) + as_float(b);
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
                if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) {
                    result.type = QEZ_VALUE_FLOAT;
                    result.data.float_value = as_float(a) - as_float(b);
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
                if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) {
                    result.type = QEZ_VALUE_FLOAT;
                    result.data.float_value = as_float(a) * as_float(b);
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
                if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) {
                    result.type = QEZ_VALUE_FLOAT;
                    result.data.float_value = as_float(a) / as_float(b);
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
                if (value.type == QEZ_VALUE_FLOAT) printf("%g", (double)value.data.float_value);
                else printf("%d", value.data.int_value);
                break;
            }

            case OP_TO_FLOAT: {
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_FLOAT\n"); return -1; }
                QezValue* value = &vm->stack[vm->sp - 1];
                if (value->type == QEZ_VALUE_INT) {
                    value->data.float_value = (float)value->data.int_value;
                    value->type = QEZ_VALUE_FLOAT;
                }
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