module

public import Styx.Spec
meta import Styx.Deriving
meta import Styx.RangeCmd

@[expose] public section

namespace Rare

open Styx

structure Config where
  unit : Bool
  deriving Repr, BEq, WireCodec

inductive Op where
  | tick
  | tap (ms : UInt32)
  | fail
  deriving Repr, BEq, WireCodec

cpp_weight Op.fail 20
cpp_range Op.tap ms (0, 1000000)
cpp_favor Op.tap ms [3000]

def step (s : Nat) : Op → Nat × UInt32
  | .tick => (0, 0)
  | .tap ms => (0, ms)
  | .fail => (s + 1, (s + 1).toUInt32)

def spec : StateMachineSpec Config Nat Op UInt32 Unit Unit where
  init      := fun _ => .ok 0
  step      := step
  observe   := fun _ => ()
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_step  := fun _ _ _ => trivial
  init_ok   := ⟨{ unit := false }, _, rfl⟩

end Rare
