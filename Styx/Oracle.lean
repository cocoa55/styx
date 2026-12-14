module

public import Styx.Spec

@[expose] public section

namespace Styx.Oracle

open WireCodec

inductive InitResult (σ : Type) where
  | decodeError
  | rejected (bytes : ByteArray)
  | ok (state : σ)

class OracleSpec (Spec : Type) where
  State   : Type
  init    : Spec → ByteArray → InitResult State
  step    : Spec → State → ByteArray → Option (State × ByteArray)
  observe : Spec → State → ByteArray
  input   : Spec → ByteArray → Option ByteArray

section Instances

variable {Config State Op Response Observable InitErr : Type}
  [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
  [SpecInput? Op]

def opInput (Op : Type) [WireCodec Op] [SpecInput? Op] (op : ByteArray) : Option ByteArray :=
  match decodeBytes (α := Op) op with
  | .error _ => none
  | .ok o => (SpecInput?.input? o).map fun l => ⟨l.toArray⟩

instance : OracleSpec (StateMachineSpec Config State Op Response Observable InitErr) where
  State := State
  init spec cfg :=
    match decodeBytes (α := Config) cfg with
    | .error _ => .decodeError
    | .ok c =>
      match spec.init c with
      | .error e => .rejected (encodeBytes e)
      | .ok s => .ok s
  step spec s op :=
    match decodeBytes (α := Op) op with
    | .error _ => none
    | .ok o =>
      let (s', r) := spec.step s o
      some (s', encodeBytes r)
  observe spec s := encodeBytes (spec.observe s)
  input _ op := opInput Op op

instance : OracleSpec (RelationalSpec Config State Op Response Observable InitErr) where
  State := State
  init spec cfg :=
    match decodeBytes (α := Config) cfg with
    | .error _ => .decodeError
    | .ok c =>
      match spec.init c with
      | .error e => .rejected (encodeBytes e)
      | .ok s => .ok s
  step spec s opAndResp :=
    match decode (α := Op) opAndResp.data.toList with
    | .error _ => none
    | .ok (o, rest) =>
      match decode (α := Response) rest with
      | .error _ => none
      | .ok (r, tail) =>
        if !tail.isEmpty then none
        else
          match spec.check s o r with
          | some s' => some (s', ByteArray.mk #[1])
          | none    => some (s,  ByteArray.mk #[0])
  observe spec s := encodeBytes (spec.observe s)
  input _ op := opInput Op op

end Instances

def input {Spec : Type} [OracleSpec Spec] (spec : Spec) (op : ByteArray) : Option ByteArray :=
  OracleSpec.input spec op

def init {Spec : Type} [OracleSpec Spec] (spec : Spec) (cfg : ByteArray) :
    InitResult (OracleSpec.State Spec) :=
  OracleSpec.init spec cfg

def step {Spec : Type} [OracleSpec Spec] (spec : Spec) (s : OracleSpec.State Spec)
    (op : ByteArray) : Option (OracleSpec.State Spec × ByteArray) :=
  OracleSpec.step spec s op

def observe {Spec : Type} [OracleSpec Spec] (spec : Spec) (s : OracleSpec.State Spec) :
    ByteArray :=
  OracleSpec.observe spec s

end Styx.Oracle
