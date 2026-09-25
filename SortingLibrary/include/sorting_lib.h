#pragma once

#include <vector>

#ifdef _WIN32
#ifdef SORTING_LIB_EXPORTS
#define SORTING_LIB_API __declspec(dllexport)
#else
#define SORTING_LIB_API __declspec(dllimport)
#endif
#else
#define SORTING_LIB_API
#endif

SORTING_LIB_API void bubbleSort(std::vector<int>& arr);
SORTING_LIB_API void insertionSort(std::vector<int>& arr);
SORTING_LIB_API void mergeSort(std::vector<int>& arr);
SORTING_LIB_API void quickSort(std::vector<int>& arr);
SORTING_LIB_API void shellSort(std::vector<int>& arr);
