#pragma once
void harnessWrite(int pin, bool value);
#define WRITE(IO, V) harnessWrite((IO), (V))
#define READ(IO) 0
