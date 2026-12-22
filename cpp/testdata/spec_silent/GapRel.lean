module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace GapRel

open Styx

structure Config where
  unit : Bool
  deriving Repr, BEq, WireCodec

inductive Op where
  | divide (a b : UInt8)
  | reset
  deriving Repr, BEq, WireCodec

def check (s : Nat) (op : Op) (r : UInt8) : Option Nat :=
  match op with
  | .divide a b => if b != 0 && r == a / b then some (s + 1) else none
  | .reset => if r == 0 then some 0 else none

instance : SpecSilent Nat Op := ⟨fun _ op => match op with | .divide _ b => b == 0 | .reset => false⟩

def spec : RelationalSpec Config Nat Op UInt8 UInt32 Unit where
  init      := fun _ => .ok 1
  check     := check
  observe   := Nat.toUInt32
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_check := fun _ _ _ _ _ _ => trivial
  init_ok   := ⟨{ unit := false }, _, rfl⟩

end GapRel
