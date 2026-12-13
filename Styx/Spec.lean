import Styx.WireCodec

namespace Styx

/-- Strongly-typed state-machine specification for Styx.
    Requires non-vacuous initialization (`init_ok`) and invariant preservation (`inv_init`, `inv_step`). -/
structure StateMachineSpec (Config State Op Response Observable InitErr : Type)
    [WireCodec Config] [WireCodec Op] [WireCodec Response]
    [WireCodec Observable] [WireCodec InitErr] where
  init      : Config → Except InitErr State
  step      : State → Op → State × Response
  observe   : State → Observable
  Invariant : State → Prop
  inv_init  : ∀ c s, init c = .ok s → Invariant s
  inv_step  : ∀ s op, Invariant s → Invariant (step s op).1
  init_ok   : ∃ c s, init c = .ok s

end Styx
