# lablog — задание 2, вариант 12

## Мой вариант

Номер в списке группы: **12**.

| Параметр | Значение |
|---|---|
| K | 2 — `std::string` / `std::vector<int32_t>` |
| S | 1 — диапазон `[from, to)` |
| M | 0 — LRU |
| F | 1 — fsync не позже каждой четвёртой операции |
| T | 0 — автоматическое уплотнение при размере журнала от 64 KiB |
| C | 0 — CRC32 |
| R | 3 — длина, payload, CRC32, нулевой padding до кратности 8 |

## Контрольные последовательности

### КП-1

На пустой базе выполнить:

```cpp
record("t1", {42});
```

Payload:

```text
01 02 00 00 00 74 31 01 00 00 00 2A 00 00 00
```

CRC32: `0x4A8BA215`.

### КП-2

Выполнить:

```cpp
erase("t1");
```

Payload tombstone:

```text
02 02 00 00 00 74 31
```

CRC32: `0x5DB6D394`.

После закрытия и повторного открытия базы `read("t1")` должен вернуть `std::nullopt`.

## Сборка и тестирование

Требуются Linux, C++ и CMake 3.16 или новее.

### Debug

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j2
ctest --test-dir build --output-on-failure
```

### Release

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j2
ctest --test-dir build-release --output-on-failure
```

### ASan/UBSan

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON
cmake --build build-asan -j2
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-asan --output-on-failure
```

Тесты проверяют операции с записями, диапазоны, LRU, бинарный формат, CRC32, восстановление журнала, сводку, уплотнение и обработку повреждённых записей.
