# S6 (Python): super property get/set when `p` is defined two levels up and overridden one level up,
# and super method calls inside a lambda.
class A:
    def __init__(self):
        self._p = 0
    @property
    def p(self):
        return "A.p=" + str(self._p)
    @p.setter
    def p(self, v):
        self._p = v
    def m(self):
        return "A.m"

class B(A):
    @property
    def p(self):
        return "B.p(" + super(B, self).p + ")"
    @p.setter
    def p(self, v):
        super(B, B).p.fset(self, v * 10)
    def m(self):
        return "B.m>" + super(B, self).m()

class C(B):
    # C does NOT override p; super.p from C must reach B's (overriding) property.
    def setViaSuper(self, v):
        super(C, C).p.fset(self, v)          # resolves B.p (MRO after C), runs B's setter
    def getViaSuper(self):
        return super(C, self).p
    def m(self):
        f = lambda: super(C, self).m()       # explicit two-arg form inside a lambda
        return "C.m>" + f()
    def m_zero_arg_in_lambda(self):
        f = lambda: super().m()              # zero-arg super inside a lambda: works only if __class__ cell is captured
        return f()

class D(A):
    # p defined at A (two levels up from E), not overridden at D
    pass

class E(D):
    @property
    def p(self):
        return "E.p"
    @p.setter
    def p(self, v):
        super(E, E).p.fset(self, v + 1)     # D has no p: MRO lookup must find A.p
    def readBase(self):
        return super(E, self).p

c = C()
c.setViaSuper(3)
print(c._p)                 # 30 (B's setter multiplies)
print(c.getViaSuper())      # B.p(A.p=30)
print(c.m())                # C.m>B.m>A.m
try:
    print(c.m_zero_arg_in_lambda())
except Exception as ex:
    print("zero-arg super in lambda:", type(ex).__name__, ex)
e = E()
e.p = 4
print(e._p)                 # 5
print(e.readBase())         # A.p=5
# super(C, C).p when p is a plain attribute/method rather than a property
try:
    print(super(C, C).m.__name__)
except Exception as ex:
    print("method via super(C,C):", type(ex).__name__)
