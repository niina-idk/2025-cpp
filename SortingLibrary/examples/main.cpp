#include <iostream>
#include <vector>
#include <string>
#include <algorithm>
#include "sorting_lib.h"

static void printVector(const std::string& label, const std::vector<int>& v) {
    std::cout << label << ": [";
    for (int i = 0; i < (int)v.size(); ++i) {
        std::cout << v[i];
        if (i + 1 < (int)v.size()) std::cout << ", ";
    }
    std::cout << "]\n";
}

int main() {
    std::vector<int> data = {
        42, -7, 13, 0, 99, 5, -21, 42, 8, 17,
        -3, 64, 1, -15, 27, 8, 33, -50, 12, 5
    };

    std::cout << "we start with:\n";
    printVector("data ", data);
    std::cout << "\n";

    std::vector<int> v;

    v = data;
    std::cout << "=== bubbleSort ===\n";
    printVector("before   ", v);
    bubbleSort(v);
    printVector("after", v);

    v = data;
    std::cout << "=== insertionSort ===\n";
    printVector("before   ", v);
    insertionSort(v);
    printVector("after", v);

    v = data;
    std::cout << "=== mergeSort ===\n";
    printVector("before   ", v);
    mergeSort(v);
    printVector("after", v);

    v = data;
    std::cout << "=== quickSort ===\n";
    printVector("before   ", v);
    quickSort(v);
    printVector("after", v);

    v = data;
    std::cout << "=== shellSort ===\n";
    printVector("before   ", v);
    shellSort(v);
    printVector("after", v);

    std::cout << "done.yupii!!\n";
    return 0;
}