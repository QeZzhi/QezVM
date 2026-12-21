#ifndef OPCODES_H
#define OPCODES_H

typedef enum {
    OP_PUSH  = 0,
    OP_LOAD  = 1,
    OP_STORE = 2,
    OP_ADD   = 3,
    OP_SUB   = 4,
    OP_MUL   = 5,
    OP_DIV   = 6,
    OP_PRINT = 7,
    OP_PRINT_STR = 8,
    OP_HALT  = 9,
    OP_PUSH_FLOAT = 10,
    OP_TO_FLOAT = 11,
    OP_PUSH_LONG = 12,
    OP_TO_LONG = 13,
    OP_PUSH_BOOL = 14,
    OP_TO_BOOL = 15,
    OP_PUSH_DOUBLE = 16,
    OP_TO_DOUBLE = 17,
    OP_EXIT = 18,
    OP_NEWLINE = 19,
    OP_EQ = 20,
    OP_GT = 21,
    OP_LT = 22,
    OP_JUMP = 23,
    OP_JUMP_IF_FALSE = 24,
    OP_PUSH_STRING = 25,
    OP_PUSH_CHAR = 26,
    OP_POP = 27,
    OP_NE = 28,
    OP_LE = 29,
    OP_GE = 30,
    OP_AND = 31,
    OP_OR = 32,
    OP_NOT = 33,
    OP_NEG = 34,
    OP_RET = 35, // Сохраняет прежний номер возврата для совместимости формата.
    OP_CALL = 36, // Переходит к функции, сохранив адрес возврата и аргументы.
    OP_ENTER = 37, // Начинает кадр вызванной функции.
    OP_LEAVE = 38 // Освобождает локальные значения перед возвратом.
} OpCode;

#endif