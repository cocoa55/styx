module

public import Styx.Spec
meta import Styx.Deriving
meta import Styx.RangeCmd

@[expose] public section

namespace Outside

open Styx

structure Op where
  ms : UInt32
  deriving Repr, BEq, WireCodec

attribute [cpp_range(0, 10)] Op.ms
cpp_favor Op ms [3, 11]

def spec : StateMachineSpec Bool Unit Op UInt32 Unit Unit where
  init      := fun _ => .ok ()
  step      := fun s op => (s, op.ms)
  observe   := fun _ => ()
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_step  := fun _ _ _ => trivial
  init_ok   := ⟨false, _, rfl⟩

end Outside
