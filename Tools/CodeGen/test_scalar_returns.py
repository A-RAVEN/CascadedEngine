"""Regression tests for the generated public C# signature guard."""
import unittest

from check_bindings import public_ulong_problems, scalar_returns


class ScalarReturns(unittest.TestCase):
    def check(self, native, managed, owner="ISample"):
        return public_ulong_problems("ISample", {"name": owner, "body": managed},
                                     scalar_uint64_returns=scalar_returns(native))

    def test_numeric(self):
        self.assertFalse(self.check("virtual uint64_t Read() = 0;", "public ulong Read()"))

    def test_nonvirtual(self):
        self.assertFalse(self.check("public: uint64_t Read(int i) const;", "public ulong Read(int i)"))
        self.assertFalse(self.check("virtual uint64_t Read(); uint64_t Read(int i);", "public ulong Read()"))
        for declaration in ("Foo* Read();", "virtual Foo *Read() = 0;", "castl::shared_ptr<Foo> Read();",
                            '[[deprecated("old")]] virtual Foo* Read() = 0;', 'API(spec) Foo *Read();'):
            self.assertTrue(self.check(declaration + " uint64_t Read(int i) const;", "public ulong Read(int i)"))
            self.assertTrue(self.check("uint64_t Read(int i) const; " + declaration, "public ulong Read()"))
        self.assertTrue(self.check("class Other { public: uint64_t Read(); };", "public ulong Read()"))

    def test_reject_handles(self):
        for native in ("virtual castl::shared_ptr<Foo> Read() = 0;",
                       "virtual uint64_t Other() = 0;",
                       "virtual uint64_t Read(int n) = 0; virtual Foo* Read() = 0;"):
            with self.subTest(native=native):
                self.assertTrue(self.check(native, "public ulong Read()"))

    def test_other_class(self):
        self.assertTrue(self.check("virtual uint64_t Read() = 0;", "public ulong Read()", "Other"))

    def test_reject_handle_parameter(self):
        self.assertTrue(self.check("virtual uint64_t Read(Foo* obj) = 0;", "public ulong Read(ulong objHandle)"))


if __name__ == "__main__":
    unittest.main()
