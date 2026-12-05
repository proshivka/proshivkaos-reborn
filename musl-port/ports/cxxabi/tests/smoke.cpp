#include <new>
#include <stdio.h>

static int constructed;
struct Global { Global() { constructed = 7; } ~Global() { constructed = 0; } };
static Global global_object;
struct Base { virtual int value() const { return 1; } virtual ~Base() {} };
struct Derived : Base { int value() const override { return 42; } };
static int make_value() { return 35; }
static int local_value()
{
    static int value = make_value();
    return value;
}
int main()
{
    Base *p = new Derived;
    int result = (constructed == 7 && p->value() == 42 && local_value() == 35) ? 0 : 1;
    delete p;
    puts(result ? "C++ ABI smoke: FAIL" : "C++ ABI smoke: OK");
    return result;
}
