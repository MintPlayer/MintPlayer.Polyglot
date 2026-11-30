<?php
// S6 (PHP): parent::m() and parent::p() (a property emulated as get/set methods) in a 3-level chain,
// and inside a closure.
class A {
    protected $_p = 0;
    public function p() { return "A.p=" . $this->_p; }
    public function set_p($v) { $this->_p = $v; }
    public function m() { return "A.m"; }
}
class B extends A {
    public function p() { return "B.p(" . parent::p() . ")"; }
    public function set_p($v) { parent::set_p($v * 10); }
    public function m() { return "B.m>" . parent::m(); }
}
class C extends B {
    // C does not override p; parent::p from C reaches B's.
    public function setViaSuper($v) { parent::set_p($v); }
    public function getViaSuper() { return parent::p(); }
    public function m() {
        $f = function () { return parent::m(); };   // closure bound to $this: parent:: resolves in C's scope
        return "C.m>" . $f();
    }
    public function arrow() {
        $f = fn() => parent::m();                   // arrow fn
        return $f();
    }
    public function staticClosure() {
        $f = static function () { return parent::m(); };  // no $this: must fail
        return $f();
    }
}
class D extends A {}
class E extends D {
    public function p() { return "E.p"; }
    public function set_p($v) { parent::set_p($v + 1); }   // D has no set_p: resolves A's
    public function readBase() { return parent::p(); }
}

$c = new C();
$c->setViaSuper(3);
echo $c->getViaSuper(), "\n";   // B.p(A.p=30)
echo $c->m(), "\n";             // C.m>B.m>A.m
echo $c->arrow(), "\n";         // B.m>A.m
try { echo $c->staticClosure(), "\n"; } catch (Throwable $t) { echo "static closure: ", get_class($t), ": ", $t->getMessage(), "\n"; }
$e = new E();
$e->set_p(4);
echo $e->readBase(), "\n";      // A.p=5
// a closure created in C, then rebound to another scope: parent:: follows the bound scope
$g = Closure::bind(function () { return parent::m(); }, new C(), B::class);
echo $g(), "\n";                // A.m (scope B -> parent is A)
