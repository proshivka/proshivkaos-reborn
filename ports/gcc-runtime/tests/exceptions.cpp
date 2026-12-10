static volatile int destroyed;
struct Cleanup { ~Cleanup() { ++destroyed; } };
struct Base { virtual ~Base() {} };
struct Derived : Base { int value; Derived() : value(42) {} };

int main()
{
    Base *p = new Derived;
    Derived *d = dynamic_cast<Derived *>(p);
    if (!d || d->value != 42) return 1;
    delete p;

    try {
        Cleanup cleanup;
        throw 7;
    } catch (int value) {
        if (value != 7) return 2;
    } catch (...) {
        return 3;
    }
    return destroyed == 1 ? 0 : 4;
}
