module

public import Styx.Spec

@[expose] public section

namespace Styx.Oracle

open WireCodec

inductive InitResult (σ : Type) where
  | decodeError
  | rejected (bytes : ByteArray)
  | ok (state : σ)

variable {Config State Op Response Observable InitErr : Type}
  [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]

def init (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (cfg : ByteArray) : InitResult State :=
  match decodeBytes (α := Config) cfg with
  | .error _ => .decodeError
  | .ok c =>
    match spec.init c with
    | .error e => .rejected (encodeBytes e)
    | .ok s => .ok s

def step (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (s : State) (op : ByteArray) : Option (State × ByteArray) :=
  match decodeBytes (α := Op) op with
  | .error _ => none
  | .ok o =>
    let (s', r) := spec.step s o
    some (s', encodeBytes r)

def observe (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (s : State) : ByteArray :=
  encodeBytes (spec.observe s)

end Styx.Oracle
