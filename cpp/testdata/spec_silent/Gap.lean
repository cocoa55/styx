module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Gap

open Styx

structure Config where
  unit : Bool
  deriving Repr, BEq, WireCodec

inductive Op where
  | divide (a b : UInt8)
  | reset
  deriving Repr, BEq, WireCodec

def step (s : Nat) : Op → Nat × UInt8
  | .divide a b => (s + 1, if b == 0 then 0 else a / b)
  | .reset => (0, 0)

instance : SpecSilent Nat Op := ⟨fun s op => match op with | .divide _ b => b == 0 && s > 0 | .reset => false⟩

def spec : StateMachineSpec Config Nat Op UInt8 UInt32 Unit where
  init      := fun _ => .ok 1
  step      := step
  observe   := Nat.toUInt32
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_step  := fun _ _ _ => trivial
  init_ok   := ⟨{ unit := false }, _, rfl⟩

end Gap
