module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Limit

open Styx

structure Config where
  unit : Bool
  deriving Repr, BEq, WireCodec

inductive Op where
  | seek (at_ : UInt32)
  deriving Repr, BEq, WireCodec

def last : UInt32 := 33554432

instance : SpecSilent Nat Op := ⟨fun _ op => match op with | .seek at_ => at_ > last⟩

def spec : StateMachineSpec Config Nat Op Bool UInt32 Unit where
  init      := fun _ => .ok 0
  step      := fun s _ => (s, true)
  observe   := Nat.toUInt32
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_step  := fun _ _ _ => trivial
  init_ok   := ⟨{ unit := false }, _, rfl⟩

end Limit
