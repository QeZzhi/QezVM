#include "../include/qezvm.h" // Предоставляет типы и состояние виртуальной машины.
#include "../include/opcodes.h" // Предоставляет символические коды байткод-инструкций.
#include <stdio.h> // Нужен для вывода значений и диагностических сообщений.
#include <inttypes.h> // Нужен для переносимого форматирования 64-битных чисел.
#include <limits.h> // Предоставляет границы целочисленных типов.
#include <math.h> // Предоставляет isfinite для проверки результатов преобразований.
#include <stdlib.h> // Предоставляет выделение и освобождение динамической памяти.
#include <string.h> // Предоставляет копирование, сравнение и длину строк.

void qezvm_init(QezVM* vm) { // Подготавливает объект VM к загрузке программы.
    vm->code = NULL; // Отмечает, что байткод пока не выделен.
    vm->code_size = 0; // Обнуляет длину загруженной программы.
    vm->ip = 0; // Ставит счётчик команд перед первой инструкцией.
    vm->sp = 0; // Очищает стек операндов.
    vm->variable_count = 0; // Очищает таблицу локальных переменных.
    vm->frame_count = 0; // Начинает новый экземпляр VM без активных вызовов.
} // Завершает инициализацию VM.

static int read_u32(QezVM* vm, uint32_t* value) { // Читает little-endian 32-битное поле из байткода.
    if (vm->ip > vm->code_size || vm->code_size - vm->ip < 4) return -1; // Не читает за концом доступного кода.
    *value = (uint32_t)vm->code[vm->ip] | // Берёт младший байт значения.
             ((uint32_t)vm->code[vm->ip + 1] << 8) | // Добавляет второй байт со сдвигом.
             ((uint32_t)vm->code[vm->ip + 2] << 16) | // Добавляет третий байт со сдвигом.
             ((uint32_t)vm->code[vm->ip + 3] << 24); // Добавляет старший байт.
    vm->ip += 4; // Перемещает IP за прочитанное поле.
    return 0; // Сообщает об успешном чтении.
} // Завершает декодирование u32.

static int read_name(QezVM* vm, char** name) { // Читает строку с 32-битной длиной из байткода.
    uint32_t length; // Хранит длину имени, следующую за опкодом.
    if (read_u32(vm, &length) != 0 || // Проверяет, что длина полностью присутствует в потоке.
        vm->ip > vm->code_size || (size_t)length > vm->code_size - vm->ip) { // Проверяет границы строковых данных.
        return -1; // Отклоняет усечённый или некорректный операнд.
    } // Завершает проверку входных данных.

    char* result = malloc((size_t)length + 1); // Выделяет место для байтов строки и завершающего нуля.
    if (!result) return -1; // Сообщает об ошибке выделения памяти.
    memcpy(result, vm->code + vm->ip, length); // Копирует имя из области инструкций.
    result[length] = '\0'; // Превращает байты имени в C-строку.
    vm->ip += length; // Передвигает IP к следующей инструкции.
    *name = result; // Передаёт владение выделенной строкой вызывающему коду.
    return 0; // Подтверждает успешное чтение.
} // Завершает чтение строкового операнда.

static int push(QezVM* vm, QezValue value, int verbose) { // Помещает значение на ограниченный стек операндов.
    if (vm->sp >= 256) { // Проверяет границу массива до записи.
        if (verbose) printf("Error: Stack overflow\n"); // Показывает причину переполнения в отладочном режиме.
        return -1; // Отклоняет push, не повреждая память.
    } // Завершает проверку ёмкости.
    vm->stack[vm->sp++] = value; // Сохраняет значение и сдвигает вершину стека.
    return 0; // Подтверждает успешное добавление.
} // Завершает операцию помещения на стек.

static void free_value(QezValue* value) { // Освобождает динамические данные значения.
    if (value->type == QEZ_VALUE_STRING) { // Только строки владеют отдельной памятью.
        free(value->data.string_value); // Освобождает принадлежащий значению текст.
        value->data.string_value = NULL; // Защищает от повторного освобождения того же указателя.
    } // Завершает освобождение строкового значения.
} // Завершает очистку значения.

static int copy_value(QezValue source, QezValue* copy) { // Создаёт независимую копию значения для загрузки переменной.
    *copy = source; // Копирует тег и простые значения без дополнительной обработки.
    if (source.type == QEZ_VALUE_STRING) { // Для строки требуется отдельное владение буфером.
        if (!source.data.string_value) return -1; // Не копирует некорректный нулевой указатель строки.
        size_t length = strlen(source.data.string_value); // Находит число символов для точного выделения.
        copy->data.string_value = malloc(length + 1); // Создаёт новый буфер вместе с завершающим нулём.
        if (!copy->data.string_value) return -1; // Передаёт вызывающему коду ошибку нехватки памяти.
        memcpy(copy->data.string_value, source.data.string_value, length + 1); // Копирует строку целиком.
    } // Завершает глубокое копирование строкового значения.
    return 0; // Сообщает об успешном копировании.
} // Завершает копирование значения.

static int is_numeric(QezValue value) { // Проверяет, разрешены ли арифметические операции над значением.
    return value.type == QEZ_VALUE_INT || // Включает стандартные целые.
           value.type == QEZ_VALUE_FLOAT || // Включает числа одинарной точности.
           value.type == QEZ_VALUE_LONG || // Включает 64-битные целые.
           value.type == QEZ_VALUE_BOOL || // Допускает bool в числовых выражениях VM.
           value.type == QEZ_VALUE_DOUBLE || // Включает числа двойной точности.
           value.type == QEZ_VALUE_CHAR; // Символы численно представляются их ASCII-кодом.
} // Завершает проверку числового типа.

static int32_t as_int32(QezValue value) { // Получает 32-битное представление целого операнда.
    if (value.type == QEZ_VALUE_BOOL) return value.data.bool_value; // Извлекает логическое значение из его поля.
    if (value.type == QEZ_VALUE_CHAR) return value.data.char_value; // Преобразует ASCII-код символа в целое.
    return value.data.int_value; // Возвращает поле int для обычных целых.
} // Завершает преобразование к int32.

static size_t find_variable(const QezVM* vm, const char* name) { // Ищет переменную только в активном кадре.
    if (vm->frame_count == 0) return vm->variable_count; // Не ищет локальные значения при отсутствии кадра.
    const QezCallFrame* frame = &vm->frames[vm->frame_count - 1]; // Ограничивает поиск текущей активацией.
    if (!frame->entered) return vm->variable_count; // Не открывает локальную область до OP_ENTER.
    for (size_t i = vm->variable_count; i > frame->local_base; i--) { // Ищет только переменные текущего кадра.
        if (strcmp(vm->variables[i - 1].name, name) == 0) return i - 1; // Возвращает ближайшее совпадение.
    } // Завершает поиск от конца массива.
    return vm->variable_count; // Использует размер массива как признак отсутствия имени.
} // Завершает поиск локальной переменной.

static float as_float(QezValue value) { // Преобразует числовой вариант в float для арифметики.
    if (value.type == QEZ_VALUE_CHAR) return (float)value.data.char_value; // Преобразует ASCII-код символа.
    if (value.type == QEZ_VALUE_FLOAT) return value.data.float_value; // Возвращает float без лишней конверсии.
    if (value.type == QEZ_VALUE_LONG) return (float)value.data.long_value; // Сужает 64-битное целое до float.
    if (value.type == QEZ_VALUE_BOOL) return (float)value.data.bool_value; // Преобразует логическое значение в число.
    return (float)value.data.int_value; // Обрабатывает int и совместимые числовые варианты.
} // Завершает преобразование к float.

static double as_double(QezValue value) { // Преобразует числовой вариант в double.
    if (value.type == QEZ_VALUE_CHAR) return (double)value.data.char_value; // Преобразует ASCII-код символа.
    if (value.type == QEZ_VALUE_DOUBLE) return value.data.double_value; // Возвращает double без потери точности.
    if (value.type == QEZ_VALUE_FLOAT) return (double)value.data.float_value; // Расширяет float до double.
    if (value.type == QEZ_VALUE_LONG) return (double)value.data.long_value; // Преобразует длинное целое.
    if (value.type == QEZ_VALUE_BOOL) return (double)value.data.bool_value; // Преобразует bool в 0 или 1.
    return (double)value.data.int_value; // Обрабатывает стандартное целое.
} // Завершает преобразование к double.

static long double as_long_double(QezValue value) { // Приводит числовой вариант к общей точности для сравнений и выхода.
    if (value.type == QEZ_VALUE_CHAR) return (long double)value.data.char_value; // Преобразует ASCII-код символа.
    if (value.type == QEZ_VALUE_DOUBLE) return (long double)value.data.double_value; // Расширяет double до общей точности.
    if (value.type == QEZ_VALUE_FLOAT) return (long double)value.data.float_value; // Расширяет float для общего сравнения.
    if (value.type == QEZ_VALUE_LONG) return (long double)value.data.long_value; // Сохраняет целое значение при расширении.
    if (value.type == QEZ_VALUE_BOOL) return (long double)value.data.bool_value; // Представляет bool как 0 или 1.
    return (long double)value.data.int_value; // Преобразует стандартное целое.
} // Завершает преобразование к long double.

static int is_truthy(QezValue value) { // Определяет логическую истинность значения для условий.
    switch (value.type) { // Выбирает правило по типу значения.
        case QEZ_VALUE_STRING: return value.data.string_value && value.data.string_value[0] != '\0'; // Непустая строка считается истинной.
        case QEZ_VALUE_CHAR: return value.data.char_value != 0; // Нулевой символ ложен, остальные истинны.
        case QEZ_VALUE_DOUBLE: return value.data.double_value != 0.0; // Ноль double считается ложью.
        case QEZ_VALUE_FLOAT: return value.data.float_value != 0.0f; // Ноль float считается ложью.
        case QEZ_VALUE_LONG: return value.data.long_value != 0; // Ноль long считается ложью.
        case QEZ_VALUE_BOOL: return value.data.bool_value != 0; // Использует сохранённое логическое значение.
        case QEZ_VALUE_INT: return value.data.int_value != 0; // Ноль int считается ложью.
    } // Завершает выбор правил истинности.
    return 0; // Считает неизвестный тип ложным для безопасного завершения.
} // Завершает проверку истинности.

static int64_t as_long(QezValue value) { // Получает 64-битное целое для операций long.
    if (value.type == QEZ_VALUE_CHAR) return (int64_t)value.data.char_value; // Преобразует ASCII-код в long.
    if (value.type == QEZ_VALUE_LONG) return value.data.long_value; // Возвращает значение без изменения.
    if (value.type == QEZ_VALUE_BOOL) return (int64_t)value.data.bool_value; // Преобразует bool в 0 или 1.
    return (int64_t)value.data.int_value; // Расширяет обычное целое до 64 бит.
} // Завершает преобразование к int64.

int qezvm_run(QezVM* vm, int verbose) { // Исполняет байткод с учётом стека вызовов.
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
    while (vm->ip < vm->code_size) { // Исполняет инструкции, пока IP остаётся в пределах загруженного кода.
        // Читаем 1 байт (опкод)
        uint8_t op = vm->code[vm->ip++]; // Считывает опкод и сразу продвигает IP.
        
        switch (op) { // Выбирает обработчик по числовому коду инструкции.
            case OP_HALT: // Обрабатывает явную остановку VM.
                // Выводим сообщение только если включена отладка
                if (verbose) printf("VM Halted.\n"); // Не смешивает диагностический вывод с обычным запуском.
                return 0; // Завершает программу с успешным статусом.

            case OP_EXIT: { // Завершает программу с явно заданным кодом выхода.
                uint32_t bits; // Хранит 32-битный операнд EXIT.
                if (read_u32(vm, &bits) != 0) { // Проверяет, что операнд целиком присутствует в байткоде.
                    if (verbose) printf("Error: Unexpected end of bytecode in EXIT\n"); // Объясняет усечённый опкод.
                    return -1; // Прерывает исполнение повреждённой программы.
                } // Завершает обработку неполного EXIT.
                return (int32_t)bits; // Возвращает код завершения вызывающей операционной системе.
            } // Завершает обработку OP_EXIT.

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

            case OP_NEWLINE: // Печатает перевод строки отдельной инструкцией.
                putchar('\n'); // Завершает текущую строку вывода программы.
                break; // Продолжает исполнение следующей инструкции.

            case OP_POP: { // Удаляет ненужный результат выражения со стека.
                if (vm->sp == 0) { // Проверяет, есть ли значение для удаления.
                    if (verbose) printf("Error: Stack underflow on POP\n"); // Показывает ошибку стека только при отладке.
                    return -1; // Останавливает VM при некорректном байткоде.
                } // Завершает проверку наличия операнда.
                QezValue value = vm->stack[--vm->sp]; // Снимает верхнее значение и уменьшает SP.
                free_value(&value); // Освобождает динамическое содержимое, например строку.
                break; // Продолжает выполнение программы.
            } // Завершает обработку OP_POP.

            case OP_JUMP: { // Выполняет безусловный переход.
                uint32_t target; // Хранит адрес назначения из байткода.
                if (read_u32(vm, &target) != 0 || target > vm->code_size) { // Проверяет операнд и границу кода.
                    if (verbose) printf("Error: Invalid JUMP target\n"); // Объясняет неверную цель перехода.
                    return -1; // Не продолжает исполнение по недопустимому адресу.
                } // Завершает проверку цели перехода.
                vm->ip = target; // Устанавливает адрес следующей инструкции.
                break; // Возвращается к циклу исполнения по новому IP.
            } // Завершает обработку OP_JUMP.

            case OP_JUMP_IF_FALSE: { // Условно переходит, потребляя проверяемое значение.
                uint32_t target; // Хранит адрес ветки для ложного условия.
                if (read_u32(vm, &target) != 0 || target > vm->code_size || // Проверяет наличие корректной цели.
                    vm->sp < 1) { // Проверяет, что условие положено на стек.
                    if (verbose) printf("Error: Invalid JUMP_IF_FALSE instruction\n"); // Сообщает о неверном опкоде.
                    return -1; // Останавливает выполнение повреждённого байткода.
                } // Завершает проверку инструкции.
                QezValue condition = vm->stack[--vm->sp]; // Снимает условие, чтобы стек не рос на циклах.
                int truthy = is_truthy(condition); // Вычисляет логическое значение любого поддерживаемого типа.
                free_value(&condition); // Освобождает условие, если оно содержит строку.
                if (!truthy) vm->ip = target; // Переходит в альтернативную ветку при ложном результате.
                break; // Продолжает исполнение с выбранного адреса.
            } // Завершает обработку OP_JUMP_IF_FALSE.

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

            case OP_PUSH: { // Загружает 32-битную целую константу.
                uint32_t bits; // Принимает сериализованное представление числа.
                if (read_u32(vm, &bits) != 0) { // Проверяет полноту операнда.
                    if (verbose) printf("Error: Unexpected end of bytecode in PUSH\n"); // Объясняет усечение инструкции.
                    return -1; // Останавливает повреждённый байткод.
                } // Завершает обработку неполного PUSH.
                QezValue value = { .type = QEZ_VALUE_INT, .data.int_value = (int32_t)bits }; // Помечает биты как тип int.
                if (push(vm, value, verbose) != 0) return -1; // Помещает константу на стек для следующей операции.
                break; // Переходит к следующей инструкции.
            } // Завершает обработку OP_PUSH.

            case OP_PUSH_FLOAT: { // Загружает константу одинарной точности.
                uint32_t bits; // Хранит сериализованные четыре байта float.
                if (read_u32(vm, &bits) != 0) { // Проверяет, что значение не обрезано.
                    if (verbose) printf("Error: Unexpected end of bytecode in PUSH_FLOAT\n"); // Показывает причину отказа.
                    return -1; // Не использует неполные данные.
                } // Завершает проверку операнда.
                QezValue value = { .type = QEZ_VALUE_FLOAT }; // Устанавливает тег типа для union.
                memcpy(&value.data.float_value, &bits, sizeof(bits)); // Восстанавливает float из сериализованных битов.
                if (push(vm, value, verbose) != 0) return -1; // Передаёт число операциям через стек.
                break; // Продолжает декодирование.
            } // Завершает обработку OP_PUSH_FLOAT.

            case OP_PUSH_DOUBLE: { // Загружает восьмибайтовую константу double.
                if (vm->ip > vm->code_size || vm->code_size - vm->ip < 8) { // Проверяет, что весь операнд доступен.
                    if (verbose) printf("Error: Unexpected end of bytecode in PUSH_DOUBLE\n"); // Объясняет усечение числа.
                    return -1; // Не читает данные за концом кода.
                } // Завершает проверку длины операнда.
                uint64_t bits = 0; // Подготавливает буфер для битового представления double.
                for (unsigned int i = 0; i < 8; i++) { // Собирает little-endian байты в 64-битное слово.
                    bits |= (uint64_t)vm->code[vm->ip + i] << (i * 8); // Сдвигает очередной байт на его место.
                } // Завершает сборку значения.
                vm->ip += 8; // Пропускает прочитанные байты операнда.
                QezValue value = { .type = QEZ_VALUE_DOUBLE }; // Помечает значение как double.
                memcpy(&value.data.double_value, &bits, sizeof(bits)); // Восстанавливает числовое представление.
                if (push(vm, value, verbose) != 0) return -1; // Помещает константу в стек операндов.
                break; // Продолжает исполнение.
            } // Завершает обработку OP_PUSH_DOUBLE.

            case OP_PUSH_LONG: { // Загружает 64-битное целое значение.
                if (vm->ip > vm->code_size || vm->code_size - vm->ip < 8) { // Проверяет полноту операнда.
                    if (verbose) printf("Error: Unexpected end of bytecode in PUSH_LONG\n"); // Объясняет обрезанный байткод.
                    return -1; // Прекращает чтение за границами кода.
                } // Завершает проверку длины.
                uint64_t bits = 0; // Собирает восемь байтов числа.
                for (unsigned int i = 0; i < 8; i++) { // Обходит байты в little-endian порядке.
                    bits |= (uint64_t)vm->code[vm->ip + i] << (i * 8); // Сдвигает очередной байт в 64-битное слово.
                } // Завершает сборку битового представления.
                vm->ip += 8; // Пропускает прочитанное значение.
                QezValue value = { .type = QEZ_VALUE_LONG }; // Устанавливает тег длинного целого.
                memcpy(&value.data.long_value, &bits, sizeof(bits)); // Восстанавливает число из битов.
                if (push(vm, value, verbose) != 0) return -1; // Помещает число на стек операндов.
                break; // Продолжает исполнение следующих инструкций.
            } // Завершает обработку OP_PUSH_LONG.

            case OP_PUSH_BOOL: { // Загружает каноническую логическую константу.
                if (vm->ip >= vm->code_size || vm->code[vm->ip] > 1) { // Принимает только байт 0 или 1.
                    if (verbose) printf("Error: Invalid boolean value\n"); // Сообщает о неверном булевом операнде.
                    return -1; // Не создаёт недопустимое значение bool.
                } // Завершает проверку boolean-байта.
                QezValue value = { // Формирует типизированное значение для стека.
                    .type = QEZ_VALUE_BOOL, // Устанавливает тег bool для union.
                    .data.bool_value = vm->code[vm->ip++] // Сохраняет байт и передвигает IP.
                }; // Завершает создание булева значения.
                if (push(vm, value, verbose) != 0) return -1; // Передаёт значение следующей инструкции.
                break; // Продолжает декодирование программы.
            } // Завершает обработку OP_PUSH_BOOL.

            case OP_PUSH_STRING: { // Создаёт строку из байтового операнда.
                char* string = NULL; // Подготавливает указатель для выделенного текста.
                if (read_name(vm, &string) != 0) { // Проверяет формат длины и содержимого строки.
                    if (verbose) printf("Error: Invalid PUSH_STRING instruction\n"); // Объясняет повреждённый операнд.
                    return -1; // Не помещает неполную строку в стек.
                } // Завершает обработку ошибки чтения строки.
                QezValue value = { // Создаёт значение, владеющее строковым буфером.
                    .type = QEZ_VALUE_STRING, // Помечает активное поле как строку.
                    .data.string_value = string // Передаёт буфер строке VM.
                }; // Завершает формирование значения.
                if (push(vm, value, verbose) != 0) { // Проверяет, что на стеке есть свободный слот.
                    free_value(&value); // Освобождает строку, если поместить её не удалось.
                    return -1; // Сообщает об ошибке переполнения.
                } // Завершает обработку неудачного push.
                break; // Продолжает исполнение программы.
            } // Завершает обработку OP_PUSH_STRING.

            case OP_PUSH_CHAR: { // Загружает однобайтовый ASCII-символ.
                if (vm->ip >= vm->code_size || vm->code[vm->ip] > 0x7f) { // Проверяет границу и допустимый диапазон ASCII.
                    if (verbose) printf("Error: Invalid PUSH_CHAR instruction\n"); // Объясняет некорректный символ.
                    return -1; // Не принимает значение вне спецификации char.
                } // Завершает проверку байта символа.
                QezValue value = { // Формирует типизированное символьное значение.
                    .type = QEZ_VALUE_CHAR, // Устанавливает тег char.
                    .data.char_value = vm->code[vm->ip++] // Сохраняет код символа и двигает IP.
                }; // Завершает создание значения.
                if (push(vm, value, verbose) != 0) return -1; // Помещает символ на стек операндов.
                break; // Переходит к следующей инструкции.
            } // Завершает обработку OP_PUSH_CHAR.

            case OP_LOAD: { // Загружает копию локальной переменной на стек выражений.
                char* name = NULL; // Принимает временное имя из байткода.
                if (read_name(vm, &name) != 0) return -1; // Прерывает исполнение при повреждённом имени.
                size_t index = find_variable(vm, name); // Находит переменную в текущем кадре.
                free(name); // Освобождает временно декодированное имя.
                if (index == vm->variable_count) { // Использует размер таблицы как признак отсутствия переменной.
                    if (verbose) printf("Error: Undefined variable\n"); // Диагностирует недопустимый LOAD.
                    return -1; // Не читает незаявленную переменную.
                } // Завершает проверку найденной переменной.
                QezValue value; // Подготавливает копию значения для выражения.
                if (copy_value(vm->variables[index].value, &value) != 0) { // Создаёт независимую копию, включая строки.
                    if (verbose) printf("Error: Could not copy variable value\n"); // Объясняет отказ копирования.
                    return -1; // Не помещает частично скопированное значение.
                } // Завершает проверку копирования.
                if (push(vm, value, verbose) != 0) { // Проверяет ёмкость стека операндов.
                    free_value(&value); // Освобождает копию при переполнении.
                    return -1; // Останавливает выполнение инструкции.
                } // Завершает обработку переполнения стека.
                break; // Продолжает исполнение.
            } // Завершает обработку OP_LOAD.

            case OP_STORE: { // Снимает значение со стека и сохраняет его в кадре.
                char* name = NULL; // Принимает имя назначения из операнда.
                if (read_name(vm, &name) != 0 || vm->sp == 0) { // Проверяет имя и наличие значения для записи.
                    free(name); // Освобождает имя, если декодирование успело его выделить.
                    if (verbose) printf("Error: Invalid STORE instruction\n"); // Объясняет некорректный STORE.
                    return -1; // Не изменяет таблицу при повреждённой инструкции.
                } // Завершает проверку операнда STORE.
                QezValue value = vm->stack[--vm->sp]; // Передаёт вершину стека переменной.
                size_t index = find_variable(vm, name); // Ищет существующее имя в текущем кадре.
                if (index == vm->variable_count) { // Создаёт запись только для новой локальной переменной.
                    if (vm->variable_count >= 256) { // Проверяет фиксированную ёмкость таблицы.
                        free(name); // Освобождает имя, не помещающееся в таблицу.
                        free_value(&value); // Освобождает значение, которое не будет сохранено.
                        if (verbose) printf("Error: Too many variables\n"); // Сообщает о лимите локальных значений.
                        return -1; // Останавливает выполнение при переполнении.
                    } // Завершает проверку размера таблицы.
                    index = vm->variable_count++; // Выбирает свободный слот и учитывает его.
                    vm->variables[index].name = name; // Передаёт переменной владение именем.
                } else { // Перезаписывает значение уже существующей переменной.
                    free(name); // Удаляет временную копию имени.
                    free_value(&vm->variables[index].value); // Освобождает старое значение перед заменой.
                } // Завершает выбор между созданием и обновлением.
                vm->variables[index].value = value; // Сохраняет новое значение с его типом.
                break; // Продолжает исполнение следующей инструкции.
            } // Завершает обработку OP_STORE.

            case OP_ADD: { // Складывает два числовых операнда.
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on ADD\n"); return -1; } // Требует оба значения на стеке.
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result; // Снимает правый и левый операнды.
                if (!is_numeric(a) || !is_numeric(b)) { // Отклоняет строки и другие нечисловые значения.
                    free_value(&a); // Освобождает левый операнд при ошибке типов.
                    free_value(&b); // Освобождает правый операнд при ошибке типов.
                    if (verbose) printf("Error: ADD requires numeric values\n"); // Объясняет требование арифметики.
                    return -1; // Прерывает исполнение несовместимой операции.
                } // Завершает проверку типов.
                if (a.type == QEZ_VALUE_DOUBLE || b.type == QEZ_VALUE_DOUBLE) { // Выбирает самый широкий тип, если есть double.
                    result.type = QEZ_VALUE_DOUBLE; // Помечает результат как double.
                    result.data.double_value = as_double(a) + as_double(b); // Суммирует в двойной точности.
                } else if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) { // Иначе сохраняет float-точность.
                    result.type = QEZ_VALUE_FLOAT; // Помечает результат как float.
                    result.data.float_value = as_float(a) + as_float(b); // Складывает числа одинарной точности.
                } else if (a.type == QEZ_VALUE_LONG || b.type == QEZ_VALUE_LONG) { // Иначе повышает целые до long при необходимости.
                    result.type = QEZ_VALUE_LONG; // Помечает результат как 64-битное целое.
                    result.data.long_value = as_long(a) + as_long(b); // Складывает значения long.
                } else { // Остальные числовые типы сводятся к int.
                    result.type = QEZ_VALUE_INT; // Помечает результат как стандартное целое.
                    result.data.int_value = as_int32(a) + as_int32(b); // Складывает 32-битные значения.
                } // Завершает выбор арифметической точности.
                vm->stack[vm->sp++] = result; // Помещает сумму вместо двух исходных операндов.
                break; // Продолжает выполнение программы.
            } // Завершает обработку OP_ADD.

            case OP_SUB: { // Вычитает правый операнд из левого.
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on SUB\n"); return -1; } // Проверяет наличие двух операндов.
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result; // Снимает значения в порядке вычисления.
                if (!is_numeric(a) || !is_numeric(b)) { // Проверяет, что оба операнда числовые.
                    free_value(&a); // Очищает левое значение при отказе.
                    free_value(&b); // Очищает правое значение при отказе.
                    if (verbose) printf("Error: SUB requires numeric values\n"); // Поясняет неверные типы.
                    return -1; // Не продолжает ошибочную арифметику.
                } // Завершает проверку типов.
                if (a.type == QEZ_VALUE_DOUBLE || b.type == QEZ_VALUE_DOUBLE) { // Сохраняет двойную точность при наличии double.
                    result.type = QEZ_VALUE_DOUBLE; // Назначает тег результата.
                    result.data.double_value = as_double(a) - as_double(b); // Выполняет double-вычитание.
                } else if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) { // Выбирает float, если double отсутствует.
                    result.type = QEZ_VALUE_FLOAT; // Назначает тег результата.
                    result.data.float_value = as_float(a) - as_float(b); // Выполняет float-вычитание.
                } else if (a.type == QEZ_VALUE_LONG || b.type == QEZ_VALUE_LONG) { // Повышает целое выражение до long.
                    result.type = QEZ_VALUE_LONG; // Назначает тег результата.
                    result.data.long_value = as_long(a) - as_long(b); // Выполняет long-вычитание.
                } else { // Использует int для оставшихся числовых типов.
                    result.type = QEZ_VALUE_INT; // Назначает тег целого результата.
                    result.data.int_value = as_int32(a) - as_int32(b); // Выполняет 32-битное вычитание.
                } // Завершает выбор типа результата.
                vm->stack[vm->sp++] = result; // Кладёт разность на место снятых операндов.
                break; // Переходит к следующей инструкции.
            } // Завершает обработку OP_SUB.

            case OP_MUL: { // Перемножает два числовых операнда.
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on MUL\n"); return -1; } // Требует два значения для умножения.
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result; // Снимает операнды и готовит результат.
                if (!is_numeric(a) || !is_numeric(b)) { // Проверяет допустимость типов.
                    free_value(&a); // Освобождает левое значение при ошибке.
                    free_value(&b); // Освобождает правое значение при ошибке.
                    if (verbose) printf("Error: MUL requires numeric values\n"); // Объясняет неподдерживаемые типы.
                    return -1; // Прекращает неверную арифметическую операцию.
                } // Завершает проверку операндов.
                if (a.type == QEZ_VALUE_DOUBLE || b.type == QEZ_VALUE_DOUBLE) { // Выбирает double как приоритетный тип.
                    result.type = QEZ_VALUE_DOUBLE; // Устанавливает тип результата.
                    result.data.double_value = as_double(a) * as_double(b); // Умножает в двойной точности.
                } else if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) { // Сохраняет float при отсутствии double.
                    result.type = QEZ_VALUE_FLOAT; // Устанавливает тип результата.
                    result.data.float_value = as_float(a) * as_float(b); // Умножает числа одинарной точности.
                } else if (a.type == QEZ_VALUE_LONG || b.type == QEZ_VALUE_LONG) { // Повышает целое выражение до long.
                    result.type = QEZ_VALUE_LONG; // Устанавливает тип результата.
                    result.data.long_value = as_long(a) * as_long(b); // Умножает 64-битные целые.
                } else { // Обрабатывает int, bool и char через 32-битное представление.
                    result.type = QEZ_VALUE_INT; // Устанавливает тип целого результата.
                    result.data.int_value = as_int32(a) * as_int32(b); // Выполняет 32-битное умножение.
                } // Завершает выбор типа результата.
                vm->stack[vm->sp++] = result; // Заменяет два операнда одним произведением.
                break; // Продолжает выполнение следующей инструкции.
            } // Завершает обработку OP_MUL.

            case OP_DIV: { // Делит левый числовой операнд на правый.
                if (vm->sp < 2) { if (verbose) printf("Error: Stack underflow on DIV\n"); return -1; } // Требует два операнда на стеке.
                QezValue b = vm->stack[--vm->sp], a = vm->stack[--vm->sp], result; // Снимает делитель и делимое.
                if (!is_numeric(a) || !is_numeric(b)) { // Проверяет числовой тип обоих значений.
                    free_value(&a); // Освобождает делимое при ошибке типов.
                    free_value(&b); // Освобождает делитель при ошибке типов.
                    if (verbose) printf("Error: DIV requires numeric values\n"); // Объясняет недопустимые операнды.
                    return -1; // Прерывает несовместимое деление.
                } // Завершает проверку типов.
                if (a.type == QEZ_VALUE_DOUBLE || b.type == QEZ_VALUE_DOUBLE) { // Выбирает double, если он присутствует.
                    if (as_double(b) == 0.0) { if (verbose) printf("Error: Division by zero\n"); return -1; } // Не допускает деление double на ноль.
                    result.type = QEZ_VALUE_DOUBLE; // Помечает результат двойной точности.
                    result.data.double_value = as_double(a) / as_double(b); // Выполняет double-деление.
                } else if (a.type == QEZ_VALUE_FLOAT || b.type == QEZ_VALUE_FLOAT) { // Выбирает float при отсутствии double.
                    result.type = QEZ_VALUE_FLOAT; // Помечает результат одинарной точности.
                    result.data.float_value = as_float(a) / as_float(b); // Делит значения float.
                } else if (a.type == QEZ_VALUE_LONG || b.type == QEZ_VALUE_LONG) { // Повышает целое деление до long.
                    if (as_long(b) == 0) { if (verbose) printf("Error: Division by zero\n"); return -1; } // Проверяет нулевой long-делитель.
                    result.type = QEZ_VALUE_LONG; // Помечает результат как 64-битное целое.
                    result.data.long_value = as_long(a) / as_long(b); // Делит значения long.
                } else { // Выполняет целочисленное деление в типе int.
                    if (as_int32(b) == 0) { // Проверяет нулевой 32-битный делитель.
                        if (verbose) printf("Error: Division by zero\n"); // Сообщает о делении на ноль.
                        return -1; // Не выполняет неопределённую операцию.
                    } // Завершает проверку делителя.
                    result.type = QEZ_VALUE_INT; // Помечает результат как int.
                    result.data.int_value = as_int32(a) / as_int32(b); // Выполняет целочисленное деление.
                } // Завершает выбор точности деления.
                vm->stack[vm->sp++] = result; // Помещает частное на стек.
                break; // Продолжает выполнение следующей инструкции.
            } // Завершает обработку OP_DIV.

            case OP_EQ: // Общий обработчик поддерживает равенство.
            case OP_NE: // Общий обработчик поддерживает неравенство.
            case OP_GT: // Общий обработчик поддерживает больше.
            case OP_GE: // Общий обработчик поддерживает больше-или-равно.
            case OP_LT: // Общий обработчик поддерживает меньше.
            case OP_LE: { // Общий обработчик поддерживает меньше-или-равно.
                if (vm->sp < 2) { // Сравнение требует два операнда.
                    if (verbose) printf("Error: Stack underflow on comparison\n"); // Диагностирует недостаток значений.
                    return -1; // Прекращает обработку повреждённого стека.
                } // Завершает проверку глубины.
                QezValue right = vm->stack[--vm->sp]; // Снимает правый операнд.
                QezValue left = vm->stack[--vm->sp]; // Снимает левый операнд.
                int result; // Хранит итог сравнения до помещения на стек.
                if (left.type == QEZ_VALUE_STRING || right.type == QEZ_VALUE_STRING) { // Разбирает отдельный случай строк.
                    if ((op != OP_EQ && op != OP_NE) || // Строки сравниваются только на равенство.
                        left.type != QEZ_VALUE_STRING || // Требует, чтобы левое значение было строкой.
                        right.type != QEZ_VALUE_STRING) { // Требует, чтобы и правое значение было строкой.
                        free_value(&left); // Освобождает левую строку при несовместимом сравнении.
                        free_value(&right); // Освобождает правую строку при несовместимом сравнении.
                        if (verbose) printf("Error: String values only support equality comparison\n"); // Объясняет ограничение строк.
                        return -1; // Отклоняет неподдерживаемый тип сравнения.
                    } // Завершает проверку строковых операндов.
                    int comparison = strcmp(left.data.string_value, right.data.string_value); // Сравнивает содержимое строк.
                    result = op == OP_EQ ? comparison == 0 : comparison != 0; // Преобразует результат strcmp в bool.
                } else if (is_numeric(left) && is_numeric(right)) { // Сравнивает совместимые числовые значения.
                    long double lhs = as_long_double(left); // Приводит левый операнд к общей числовой точности.
                    long double rhs = as_long_double(right); // Приводит правый операнд к общей числовой точности.
                    switch (op) { // Выбирает знак сравнения по исходному опкоду.
                        case OP_EQ: result = lhs == rhs; break; // Проверяет точное числовое равенство.
                        case OP_NE: result = lhs != rhs; break; // Проверяет числовое неравенство.
                        case OP_GT: result = lhs > rhs; break; // Проверяет отношение «больше».
                        case OP_GE: result = lhs >= rhs; break; // Проверяет отношение «больше или равно».
                        case OP_LT: result = lhs < rhs; break; // Проверяет отношение «меньше».
                        default: result = lhs <= rhs; break; // Для последнего варианта проверяет «меньше или равно».
                    } // Завершает выбор сравнения.
                } else { // Отклоняет смешанные строковые и нечисловые значения.
                    free_value(&left); // Освобождает левый операнд при несовместимости типов.
                    free_value(&right); // Освобождает правый операнд при несовместимости типов.
                    if (verbose) printf("Error: Comparison requires compatible values\n"); // Объясняет требование типов.
                    return -1; // Не создаёт фиктивный булев результат.
                } // Завершает обработку неподдерживаемых типов.
                free_value(&left); // Освобождает левое значение после успешного сравнения.
                free_value(&right); // Освобождает правое значение после успешного сравнения.
                QezValue value = { // Формирует типизированный результат сравнения.
                    .type = QEZ_VALUE_BOOL, // Сохраняет результат в логическом формате.
                    .data.bool_value = result // Передаёт вычисленное значение true или false.
                }; // Завершает создание bool.
                if (push(vm, value, verbose) != 0) return -1; // Помещает результат сравнения на стек.
                break; // Продолжает выполнение программы.
            } // Завершает общий обработчик сравнений.

            case OP_AND: // Обрабатывает логическое И через общий блок.
            case OP_OR: { // Обрабатывает логическое ИЛИ теми же правилами истинности.
                if (vm->sp < 2) { // Требует два значения для бинарной логики.
                    if (verbose) printf("Error: Stack underflow on logical operation\n"); // Диагностирует нехватку операндов.
                    return -1; // Прекращает обработку неполного стека.
                } // Завершает проверку операндов.
                QezValue right = vm->stack[--vm->sp]; // Снимает правый логический операнд.
                QezValue left = vm->stack[--vm->sp]; // Снимает левый логический операнд.
                int left_truthy = is_truthy(left); // Преобразует левое значение к truthiness.
                int right_truthy = is_truthy(right); // Преобразует правое значение к truthiness.
                free_value(&left); // Освобождает левый операнд после вычисления.
                free_value(&right); // Освобождает правый операнд после вычисления.
                QezValue value = { // Формирует логический результат бинарной операции.
                    .type = QEZ_VALUE_BOOL, // Помечает результат как bool.
                    .data.bool_value = op == OP_AND // Выбирает формулу по опкоду.
                        ? left_truthy && right_truthy // И истинно, только если истинны оба операнда.
                        : left_truthy || right_truthy // ИЛИ истинно, если истинен хотя бы один операнд.
                }; // Завершает создание результата логики.
                if (push(vm, value, verbose) != 0) return -1; // Помещает bool на стек.
                break; // Продолжает выполнение следующей инструкции.
            } // Завершает обработку OP_AND и OP_OR.

            case OP_NOT: { // Инвертирует truthiness одного значения.
                if (vm->sp < 1) { // Требует один операнд на стеке.
                    if (verbose) printf("Error: Stack underflow on NOT\n"); // Сообщает о нехватке значения.
                    return -1; // Останавливает некорректный опкод.
                } // Завершает проверку стека.
                QezValue operand = vm->stack[--vm->sp]; // Снимает операнд до вычисления.
                int result = !is_truthy(operand); // Меняет истинное значение на false и наоборот.
                free_value(&operand); // Освобождает строковый операнд, если он был строкой.
                QezValue value = { // Упаковывает результат в bool.
                    .type = QEZ_VALUE_BOOL, // Устанавливает логический тег.
                    .data.bool_value = result // Сохраняет результат отрицания.
                }; // Завершает формирование значения.
                if (push(vm, value, verbose) != 0) return -1; // Возвращает результат выражению.
                break; // Продолжает выполнение.
            } // Завершает обработку OP_NOT.

            case OP_NEG: { // Меняет знак числового операнда.
                if (vm->sp < 1) { // Проверяет наличие значения для отрицания.
                    if (verbose) printf("Error: Stack underflow on NEG\n"); // Диагностирует пустой стек.
                    return -1; // Не продолжает неверный опкод.
                } // Завершает проверку стека.
                QezValue operand = vm->stack[--vm->sp]; // Снимает значение, знак которого нужно изменить.
                if (!is_numeric(operand)) { // Унарный минус допустим только для чисел.
                    free_value(&operand); // Освобождает отвергнутый динамический операнд.
                    if (verbose) printf("Error: NEG requires a numeric value\n"); // Объясняет ошибку типа.
                    return -1; // Прерывает несовместимую операцию.
                } // Завершает проверку числового типа.
                QezValue value; // Готовит контейнер результата отрицания.
                if (operand.type == QEZ_VALUE_DOUBLE) { // Сохраняет double-точность исходного значения.
                    value.type = QEZ_VALUE_DOUBLE; // Помечает результат как double.
                    value.data.double_value = -operand.data.double_value; // Инвертирует знак double.
                } else if (operand.type == QEZ_VALUE_FLOAT) { // Сохраняет float-точность.
                    value.type = QEZ_VALUE_FLOAT; // Помечает результат как float.
                    value.data.float_value = -operand.data.float_value; // Инвертирует знак float.
                } else if (operand.type == QEZ_VALUE_LONG) { // Обрабатывает 64-битное целое отдельно для проверки границы.
                    if (operand.data.long_value == INT64_MIN) { // Минимум long нельзя отрицать без переполнения.
                        free_value(&operand); // Освобождает операнд до ошибки.
                        if (verbose) printf("Error: NEG integer overflow\n"); // Объясняет переполнение.
                        return -1; // Не выполняет неопределённое отрицание.
                    } // Завершает проверку диапазона long.
                    value.type = QEZ_VALUE_LONG; // Помечает результат как long.
                    value.data.long_value = -operand.data.long_value; // Инвертирует знак длинного целого.
                } else { // Преобразует bool и char в стандартный числовой результат.
                    int32_t integer = as_int32(operand); // Получает числовое представление операнда.
                    if (integer == INT32_MIN) { // Минимум int32 нельзя отрицать в том же типе.
                        free_value(&operand); // Освобождает операнд перед выходом.
                        if (verbose) printf("Error: NEG integer overflow\n"); // Сообщает о выходе за диапазон.
                        return -1; // Отклоняет переполняющее отрицание.
                    } // Завершает проверку диапазона int.
                    value.type = QEZ_VALUE_INT; // Нормализует результат к int.
                    value.data.int_value = -integer; // Инвертирует знак 32-битного числа.
                } // Завершает выбор числового представления.
                free_value(&operand); // Освобождает исходное значение после вычисления.
                if (push(vm, value, verbose) != 0) return -1; // Помещает отрицательное значение на стек.
                break; // Продолжает выполнение программы.
            } // Завершает обработку OP_NEG.

            case OP_PRINT: { // Печатает значение со стека в соответствии с его типом.
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on PRINT\n"); return -1; } // Проверяет наличие значения для вывода.
                QezValue value = vm->stack[--vm->sp]; // Снимает печатаемое значение со стека.
                if (value.type == QEZ_VALUE_STRING) { // Отдельно обрабатывает строковый буфер.
                    if (value.data.string_value) fputs(value.data.string_value, stdout); // Печатает строку, если указатель допустим.
                } else if (value.type == QEZ_VALUE_CHAR) putchar(value.data.char_value); // Печатает ASCII-символ напрямую.
                else if (value.type == QEZ_VALUE_DOUBLE) printf("%.17g", value.data.double_value); // Сохраняет точность при выводе double.
                else if (value.type == QEZ_VALUE_FLOAT) printf("%g", (double)value.data.float_value); // Форматирует float через double.
                else if (value.type == QEZ_VALUE_LONG) printf("%" PRId64, value.data.long_value); // Использует переносимый спецификатор int64.
                else if (value.type == QEZ_VALUE_BOOL) printf("%d", value.data.bool_value); // Выводит логическое значение как 0 или 1.
                else if (value.type == QEZ_VALUE_INT) printf("%d", value.data.int_value); // Выводит обычное целое.
                else { // Защищает VM от неизвестного тега значения.
                    free_value(&value); // Освобождает значение перед аварийным выходом.
                    if (verbose) printf("Error: Unsupported value type in PRINT\n"); // Объясняет неподдерживаемый тип.
                    return -1; // Прерывает вывод неизвестного представления.
                } // Завершает выбор формата печати.
                free_value(&value); // Освобождает динамическую строку после печати.
                break; // Продолжает выполнение программы.
            } // Завершает обработку OP_PRINT.

            case OP_TO_FLOAT: { // Преобразует числовую вершину стека к float.
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_FLOAT\n"); return -1; } // Требует значение для конверсии.
                QezValue* value = &vm->stack[vm->sp - 1]; // Изменяет вершину на месте без изменения глубины.
                if (!is_numeric(*value)) { // Запрещает конвертацию нечислового значения.
                    if (verbose) printf("Error: TO_FLOAT requires a numeric value\n"); // Объясняет требование инструкции.
                    return -1; // Оставляет выполнение при неверном типе.
                } // Завершает проверку числового операнда.
                if (value->type == QEZ_VALUE_INT) { // Преобразует int в float.
                    value->data.float_value = (float)value->data.int_value; // Записывает результат конверсии.
                    value->type = QEZ_VALUE_FLOAT; // Обновляет тег после записи float-поля.
                } else if (value->type == QEZ_VALUE_LONG) { // Преобразует long в float.
                    value->data.float_value = (float)value->data.long_value; // Сужает длинное целое.
                    value->type = QEZ_VALUE_FLOAT; // Переключает активное поле union.
                } else if (value->type == QEZ_VALUE_BOOL) { // Преобразует bool в float.
                    value->data.float_value = (float)value->data.bool_value; // Переводит 0/1 в число.
                    value->type = QEZ_VALUE_FLOAT; // Обновляет тип значения.
                } else if (value->type == QEZ_VALUE_DOUBLE) { // Преобразует double в float.
                    value->data.float_value = (float)value->data.double_value; // Выполняет сужение точности.
                    value->type = QEZ_VALUE_FLOAT; // Помечает сохранённое число как float.
                } else if (value->type == QEZ_VALUE_CHAR) { // Преобразует ASCII-код в float.
                    value->data.float_value = (float)value->data.char_value; // Использует числовой код символа.
                    value->type = QEZ_VALUE_FLOAT; // Задаёт целевой тип значения.
                } // Завершает ветвление по исходному типу.
                break; // Продолжает исполнение с преобразованной вершиной.
            } // Завершает обработку OP_TO_FLOAT.

            case OP_TO_DOUBLE: { // Преобразует числовую вершину стека к double.
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_DOUBLE\n"); return -1; } // Проверяет наличие операнда.
                QezValue* value = &vm->stack[vm->sp - 1]; // Получает адрес верхнего значения для преобразования на месте.
                if (!is_numeric(*value)) { // Проверяет тип перед чтением числового поля.
                    if (verbose) printf("Error: TO_DOUBLE requires a numeric value\n"); // Объясняет недопустимый операнд.
                    return -1; // Не интерпретирует нечисловое поле как double.
                } // Завершает проверку типа.
                value->data.double_value = as_double(*value); // Сохраняет преобразованное число в union.
                value->type = QEZ_VALUE_DOUBLE; // Помечает поле double активным.
                break; // Продолжает выполнение программы.
            } // Завершает обработку OP_TO_DOUBLE.

            case OP_TO_LONG: { // Преобразует поддерживаемое числовое значение к long.
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_LONG\n"); return -1; } // Требует вершину для конверсии.
                QezValue* value = &vm->stack[vm->sp - 1]; // Получает значение для преобразования на месте.
                if (!is_numeric(*value)) { // Отклоняет нечисловые теги.
                    if (verbose) printf("Error: TO_LONG requires a numeric value\n"); // Объясняет требование типа.
                    return -1; // Не интерпретирует неподходящее поле как число.
                } // Завершает проверку числового значения.
                if (value->type == QEZ_VALUE_FLOAT) { // Требует диапазонную проверку для float-to-long.
                    long double number = value->data.float_value; // Расширяет вход для проверки границ.
                    if (!isfinite((double)number) || // Отклоняет бесконечность и NaN.
                        number < (long double)INT64_MIN || // Проверяет нижнюю границу int64.
                        number >= 9223372036854775808.0L) { // Проверяет верхнюю границу, не представимую как int64.
                        if (verbose) printf("Error: Float value is out of range for long\n"); // Объясняет переполнение преобразования.
                        return -1; // Не выполняет неопределённое преобразование.
                    } // Завершает проверку диапазона float.
                    value->data.long_value = (int64_t)number; // Сохраняет допустимое целое значение.
                    value->type = QEZ_VALUE_LONG; // Помечает long-поле активным.
                } else if (value->type == QEZ_VALUE_INT) { // Расширяет обычное целое в long.
                    value->data.long_value = value->data.int_value; // Сохраняет числовое значение без потерь.
                    value->type = QEZ_VALUE_LONG; // Обновляет тип после преобразования.
                } else if (value->type == QEZ_VALUE_BOOL) { // Преобразует bool в long.
                    value->data.long_value = value->data.bool_value; // Сохраняет 0 или 1.
                    value->type = QEZ_VALUE_LONG; // Помечает значение целевым типом.
                } else if (value->type == QEZ_VALUE_CHAR) { // Преобразует ASCII-код символа в long.
                    value->data.long_value = value->data.char_value; // Сохраняет код как целое число.
                    value->type = QEZ_VALUE_LONG; // Обновляет тег значения.
                } // Завершает преобразование допустимых исходных типов.
                break; // Продолжает исполнение программы.
            } // Завершает обработку OP_TO_LONG.

            case OP_TO_BOOL: { // Преобразует числовую вершину стека в bool только для 0 или 1.
                if (vm->sp < 1) { if (verbose) printf("Error: Stack underflow on TO_BOOL\n"); return -1; } // Требует значение для проверки.
                QezValue* value = &vm->stack[vm->sp - 1]; // Преобразует операнд на месте.
                int is_valid = 1; // По умолчанию типизированный bool уже допустим.
                int32_t boolean = 0; // Подготавливает нормализованное значение 0 или 1.
                if (!is_numeric(*value)) { // Запрещает логическую конверсию из строки и других нечисловых типов.
                    if (verbose) printf("Error: TO_BOOL requires a numeric value\n"); // Объясняет требование инструкции.
                    return -1; // Не использует неподходящий тип.
                } // Завершает проверку числового источника.
                if (value->type == QEZ_VALUE_INT) { // Проверяет целочисленный вариант.
                    is_valid = value->data.int_value == 0 || value->data.int_value == 1; // Принимает только канонические bool-значения.
                    boolean = value->data.int_value; // Сохраняет входное значение после проверки.
                } else if (value->type == QEZ_VALUE_LONG) { // Проверяет 64-битное целое.
                    is_valid = value->data.long_value == 0 || value->data.long_value == 1; // Ограничивает преобразование нулём и единицей.
                    boolean = (int32_t)value->data.long_value; // Сужает только уже проверенное значение.
                } else if (value->type == QEZ_VALUE_FLOAT) { // Проверяет значение float.
                    is_valid = value->data.float_value == 0.0f || value->data.float_value == 1.0f; // Принимает только точные 0 и 1.
                    boolean = value->data.float_value == 1.0f; // Нормализует единицу в true.
                } else if (value->type == QEZ_VALUE_DOUBLE) { // Проверяет значение double.
                    is_valid = value->data.double_value == 0.0 || value->data.double_value == 1.0; // Принимает только точные 0 и 1.
                    boolean = value->data.double_value == 1.0; // Нормализует единицу в true.
                } else if (value->type == QEZ_VALUE_CHAR) { // Проверяет код ASCII-символа.
                    is_valid = value->data.char_value == 0 || value->data.char_value == 1; // Разрешает только значения, эквивалентные bool.
                    boolean = value->data.char_value; // Сохраняет уже ограниченный код.
                } else { // Исходный тип уже bool.
                    boolean = value->data.bool_value; // Копирует имеющееся логическое значение.
                } // Завершает проверку по исходному типу.
                if (!is_valid) { // Отклоняет значения вне канонического диапазона bool.
                    if (verbose) printf("Error: bool must be initialized with true, false, 1, or 0\n"); // Объясняет разрешённые литералы.
                    return -1; // Не меняет тег некорректного значения.
                } // Завершает проверку допустимости.
                value->type = QEZ_VALUE_BOOL; // Устанавливает тег преобразованного значения.
                value->data.bool_value = boolean; // Записывает нормализованное значение.
                break; // Продолжает выполнение программы.
            } // Завершает обработку OP_TO_BOOL.

            case OP_PRINT_STR: { // Печатает строковые байты, встроенные непосредственно в код.
                uint32_t len; // Хранит длину строкового операнда.
                if (read_u32(vm, &len) != 0 || // Проверяет, что поле длины доступно.
                    vm->ip > vm->code_size || (size_t)len > vm->code_size - vm->ip) return -1; // Защищает чтение от выхода за код.
                for (uint32_t i = 0; i < len; i++) { // Выводит каждый байт строки по порядку.
                    printf("%c", vm->code[vm->ip + i]); // Печатает символ текущей позиции.
                } // Завершает вывод строки.
                vm->ip += len; // Пропускает встроенные данные перед следующей инструкцией.
                break; // Продолжает исполнение байткода.
            } // Завершает обработку OP_PRINT_STR.

            default: // Обрабатывает опкод, для которого нет реализации.
                if (verbose) printf("Error: Unknown opcode 0x%02X at IP %zu\n", op, vm->ip - 1); // Указывает байт и его позицию.
                return -1; // Останавливает VM на неизвестной инструкции.
        } // Завершает диспетчеризацию опкода.
    } // Завершает цикл, если IP достиг конца байткода.
    return 0; // Считает естественное достижение конца успешным завершением.
} // Завершает исполнение программы.

void qezvm_free(QezVM* vm) { // Освобождает все ресурсы, принадлежащие VM.
    if (vm->code) { // Проверяет, был ли выделен буфер байткода.
        free(vm->code); // Освобождает загруженную программу.
        vm->code = NULL; // Обнуляет указатель, чтобы не оставить висячую ссылку.
    } // Завершает очистку кода.
    for (size_t i = 0; i < vm->sp; i++) { // Освобождает значения, оставшиеся на стеке.
        free_value(&vm->stack[i]); // Удаляет динамические ресурсы значений, например строки.
    } // Завершает очистку стека.
    vm->sp = 0; // Сбрасывает вершину после очистки.
    for (size_t i = 0; i < vm->variable_count; i++) { // Освобождает имена и значения переменных.
        free(vm->variables[i].name); // Удаляет скопированное имя переменной.
        vm->variables[i].name = NULL; // Обнуляет указатель после освобождения.
        free_value(&vm->variables[i].value); // Освобождает содержимое значения.
    } // Завершает очистку таблицы переменных.
    vm->variable_count = 0; // Сбрасывает число занятых записей.
} // Завершает освобождение состояния VM.