module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Pick

open Styx

structure Op where
  x : UInt8
  deriving Repr, BEq, WireCodec

def allows (op : Op) (r : UInt16) : Bool := r == op.x.toUInt16 || r == op.x.toUInt16 + 1

def spec : RelationalSpec Unit Nat Op UInt16 Unit Unit where
  init      := fun _ => .ok 0
  check     := fun n op r => if allows op r then some (n + 1) else none
  observe   := fun _ => ()
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_check := fun _ _ _ _ _ _ => trivial
  init_ok   := ⟨(), 0, rfl⟩

end Pick
