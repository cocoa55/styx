module

public import Styx.WireCodec

@[expose] public section

namespace Styx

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

structure RelationalSpec (Config State Op Response Observable InitErr : Type)
    [WireCodec Config] [WireCodec Op] [WireCodec Response]
    [WireCodec Observable] [WireCodec InitErr] where
  init      : Config → Except InitErr State
  check     : State → Op → Response → Option State
  observe   : State → Observable
  Invariant : State → Prop
  inv_init  : ∀ c s, init c = .ok s → Invariant s
  inv_check : ∀ s op resp s', Invariant s → check s op resp = some s' → Invariant s'
  init_ok   : ∃ c s, init c = .ok s

class SpecInput (Op : Type) where
  input : Op → List UInt8

class SpecInput? (Op : Type) where
  input? : Op → Option (List UInt8)

instance (priority := low) {Op : Type} : SpecInput? Op := ⟨fun _ => none⟩

instance {Op : Type} [SpecInput Op] : SpecInput? Op := ⟨fun o => some (SpecInput.input o)⟩

class SpecSilent (State Op : Type) where
  silent : State → Op → Bool

class SpecSilent? (State Op : Type) where
  silent? : State → Op → Bool

instance (priority := low) {State Op : Type} : SpecSilent? State Op := ⟨fun _ _ => false⟩

instance {State Op : Type} [SpecSilent State Op] : SpecSilent? State Op := ⟨SpecSilent.silent⟩

namespace StateMachineSpec

variable {Config State Op Response Observable InitErr : Type}
  [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]

def encodeTrace (c : Config) (ops : List Op) : List UInt8 :=
  WireCodec.encode c ++ ops.flatMap WireCodec.encode

def runSteps (spec : StateMachineSpec Config State Op Response Observable InitErr) :
    State → List Op → List UInt8
  | _, [] => []
  | s, op :: rest =>
    let (s', r) := spec.step s op
    WireCodec.encode r ++ WireCodec.encode (spec.observe s') ++ spec.runSteps s' rest

def transcript (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (c : Config) (ops : List Op) : List UInt8 :=
  match spec.init c with
  | .error e => 1 :: WireCodec.encode e
  | .ok s => 0 :: (WireCodec.encode (spec.observe s) ++ spec.runSteps s ops)

end StateMachineSpec

end Styx
