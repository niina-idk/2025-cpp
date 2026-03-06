#include <iostream>
#include <stdio.h>
#define _CRT_SECURE_NO_WARNINGS

class ArrayList
{
public:
	double* data;
	int size;
	int capacity;

	ArrayList()
	{
		size = 0;
		capacity = 4;
		data = new double[capacity];
	}

	~ArrayList()
	{
		delete[] data;
	}

	void resize(int new_cap)
	{
		double* newData = new double[new_cap];

		for (int i = 0; i < size; i++)
		{
			newData[i] = data[i];
		}
		delete[] data;
		data = newData;
		capacity = new_cap;
	}
	
	void add(double value)
	{
		if (size == capacity)
		{
			resize(capacity * 2);
		}

		data[size] = value;
		size++;

	}

	double get(int index)
	{
		if (index < 0 || index >= size)
		{
			printf("Глупи юзер ввёл индекс %d вне [0, %d] (гейская ошибка)\n", index, size);
			return 0.0;
		}
		return data[index];
	}

	void set(int index, double value)
	{
		if (index < 0 || index >= size)
		{
			printf("Глупи юзер ввёл индекс %d вне [0, %d] (гейская ошибка)\n", index, size);
			return;
		}
		data[index] = value;
	}

	void remove(int index)
	{
		if (index < 0 || index >= size)
		{
			printf("Глупи юзер ввёл индекс %d вне [0, %d] (гейская ошибка)\n", index, size);
			return;
		}
		for (int i = index; i < size - 1; i++)
		{
			data[i] = data[i + 1];
		}
		--size;
	}

	int getSize()
	{
		return size;
	}

	void print()
	{
		std::cout << "[";
		for (int i = 0; i < size; i++)
		{
			std::cout << data[i];
		}
		std::cout << "]" << std::endl;
	}

	void insert(int index, double value)
	{
		if (index < 0 || index > size)
		{
			printf("Глупи юзер ввёл индекс %d вне [0, %d] (гейская ошибка)\n", index, size);
			return;
		}

		if (size == capacity)
		{
			resize(capacity * 2);
		}

		for (int i = size; i > index; i--)
		{
			data[i] = data[i - 1];
		}
		data[index] = value;
		size++;
	}

	void clear()
	{
		size = 0;
	}

	bool contains(double value)
	{
		for (int i = 0; i < size; i++)
		{
			if (data[i] == value)
			{
				return true;
			}
		}
		return false;
	}
};

int main(int argc, char** argv)
{
	ArrayList list;
	list.add(1.5);
	list.add(2.7);
	list.add(3.2);
	list.add(4.8);
	list.add(5.1);

	std::cout << "вот они слева направо:";
	list.print();
    FILE* file = NULL;
	file = fopen("list.bin", "wb");
	if (file)
	{
		fwrite(&list.size, sizeof(int), 1, file);
		fwrite(&list.capacity, sizeof(int), 1, file);
		fwrite(list.data, sizeof(double), list.size, file);
		fclose(file);
	}
	
	ArrayList newList;
	file = fopen("list.bin", "rb");
	if (file) 
	{
		int readSize, readCapacity;
		fread(&readSize, sizeof(int), 1, file);
		fread(&readCapacity, sizeof(int), 1, file);
		delete[] newList.data;
		newList.data = new double[readCapacity];
		newList.size = readSize;
		newList.capacity = readCapacity;
		fread(newList.data, sizeof(double), readSize, file);
		fclose(file);
		printf("на\n");
		newList.print();
	}
	return 0;
}
