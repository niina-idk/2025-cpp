# wavebench — задание 3, вариант 12

## Мой вариант

Номер в списке группы: **12**.

| Параметр | Значение |
|---|---|
| T | 0 — жёсткая заделка, на границе `u = 0` |
| H | 1 — затухание, `gamma = 0.05` |
| G | 0 — горизонтальные полосы |
| W | 1 — автоматическое число потоков, от 2 до 16 |
| S | 1 — ранний останов по амплитуде |
| K | 24 — сохранение кадра каждые 24 шага |

## Контрольный прогон

Сетка `12 × 9`, `rho = 0.5`, `gamma = 0.05`.

Начальные условия:

```text
u^-1 = u^0
u^0[i,j] = 0.1 * sin(pi*i/11) * sin(pi*j/8)
```

| Узел | Начальное значение | Шаг 1 | Шаг 2 |
|---|---:|---:|---:|
| `(5,4)` | 0.09898214418809327 | 0.09321012448061647 | 0.08214697365488759 |
| `(0,4)` | 0 | 0 | 0 |

Узел `(0,4)` находится на закреплённой границе, поэтому его значение остаётся нулевым.

## Сборка и тестирование

Требуются Linux, C++20, GCC 12+ или Clang 15+, CMake 3.16 или новее.

**Debug:**

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

**Release:**

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
ctest --test-dir build-release --output-on-failure
```

**ASan/UBSan:**

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN_UBSAN=ON
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure
```

**ThreadSanitizer:**

```bash
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DENABLE_TSAN=ON
cmake --build build-tsan -j
ctest --test-dir build-tsan --output-on-failure
```

Тесты проверяют численную схему, граничные условия, контрольный прогон, совпадение последовательного и параллельного расчётов, остановку, обработку численных ошибок, снимки и повторный запуск.

## Примечание

При `gamma = 0.05` дискретная энергия может немного увеличиваться на отдельных соседних шагах. Поэтому энергетический тест проверяет спад огибающей и общее затухание. Тест сходимости выполняется отдельно при `gamma = 0` с аналитически согласованным начальным предыдущим слоем.
