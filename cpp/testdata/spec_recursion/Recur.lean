module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Recur

open Styx

structure Config where
  unit : Bool
  deriving Repr, BEq, WireCodec

inductive Op where
  | push
  | depth
  deriving Repr, BEq, WireCodec

def count : Nat → Nat
  | 0 => 0
  | n + 1 => count n + 1

def step (s : Nat) : Op → Nat × UInt32
  | .push => (s + 1, UInt32.ofNat (s + 1))
  | .depth => (s, if s ≥ 1 then UInt32.ofNat (count (s * 2 ^ 21)) else 0)

def spec : Styx.StateMachineSpec Config Nat Op UInt32 Unit Unit where
  init      := fun _ => .ok 0
  step      := step
  observe   := fun _ => ()
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_step  := fun _ _ _ => trivial
  init_ok   := ⟨{ unit := false }, _, rfl⟩

end Recur
