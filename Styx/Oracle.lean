module

public import Styx.Spec
public import Styx.Linearize

@[expose] public section

namespace Styx.Oracle

open WireCodec
open Styx.Linearize

structure Held (σ : Type) where
  state : σ
  boxed : Unit := ()

inductive InitResult (σ : Type) where
  | decodeError
  | rejected (bytes : ByteArray)
  | ok (state : Held σ)

class OracleSpec (Spec : Type) where
  State     : Type
  init      : Spec → ByteArray → InitResult State
  step      : Spec → Held State → ByteArray → Option (Held State × ByteArray)
  observe   : Spec → Held State → ByteArray
  silent    : Spec → Held State → ByteArray → Bool
  input     : Spec → ByteArray → Option ByteArray
  linearize : Spec → ByteArray → UInt64 → Option ByteArray

section Instances

variable {Config State Op Response Observable InitErr : Type}
  [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
  [SpecInput? Op] [SpecSilent? State Op] [StateEq? State] [StateHash? State]

def opInput (Op : Type) [WireCodec Op] [SpecInput? Op] (op : ByteArray) : Option ByteArray :=
  match decodeBytes (α := Op) op with
  | .error _ => none
  | .ok o => (SpecInput?.input? o).map fun l => ⟨l.toArray⟩

def opSilent {State : Type} (Op : Type) [WireCodec Op] [SpecSilent? State Op] (s : State) (op : ByteArray) : Bool :=
  match decodeBytes (α := Op) op with
  | .error _ => false
  | .ok o => SpecSilent?.silent? s o

instance : OracleSpec (StateMachineSpec Config State Op Response Observable InitErr) where
  State := State
  init spec cfg :=
    match decodeBytes (α := Config) cfg with
    | .error _ => .decodeError
    | .ok c =>
      match spec.init c with
      | .error e => .rejected (encodeBytes e)
      | .ok s => .ok { state := s }
  step spec s op :=
    match decodeBytes (α := Op) op with
    | .error _ => none
    | .ok o =>
      let (s', r) := spec.step s.state o
      some ({ state := s' }, encodeBytes r)
  observe spec s := encodeBytes (spec.observe s.state)
  silent _ s op := opSilent Op s.state op
  input _ op := opInput Op op
  linearize spec hist maxSteps := checkHistoryBytes spec hist maxSteps

instance : OracleSpec (RelationalSpec Config State Op Response Observable InitErr) where
  State := State
  init spec cfg :=
    match decodeBytes (α := Config) cfg with
    | .error _ => .decodeError
    | .ok c =>
      match spec.init c with
      | .error e => .rejected (encodeBytes e)
      | .ok s => .ok { state := s }
  step spec s opAndResp :=
    match decode (α := Op) opAndResp.data.toList with
    | .error _ => none
    | .ok (o, rest) =>
      match decode (α := Response) rest with
      | .error _ => none
      | .ok (r, tail) =>
        if !tail.isEmpty then none
        else
          match spec.check s.state o r with
          | some s' => some ({ state := s' }, ByteArray.mk #[1])
          | none    => some (s,  ByteArray.mk #[0])
  observe spec s := encodeBytes (spec.observe s.state)
  silent _ s op := opSilent Op s.state op
  input _ op := opInput Op op
  linearize spec hist maxSteps := checkHistoryRelationalBytes spec hist maxSteps

end Instances

def input {Spec : Type} [OracleSpec Spec] (spec : Spec) (op : ByteArray) : Option ByteArray :=
  OracleSpec.input spec op

def init {Spec : Type} [OracleSpec Spec] (spec : Spec) (cfg : ByteArray) :
    InitResult (OracleSpec.State Spec) :=
  OracleSpec.init spec cfg

def step {Spec : Type} [OracleSpec Spec] (spec : Spec) (s : Held (OracleSpec.State Spec))
    (op : ByteArray) : Option (Held (OracleSpec.State Spec) × ByteArray) :=
  OracleSpec.step spec s op

def silent {Spec : Type} [OracleSpec Spec] (spec : Spec) (s : Held (OracleSpec.State Spec)) (op : ByteArray) : Bool :=
  OracleSpec.silent spec s op

def observe {Spec : Type} [OracleSpec Spec] (spec : Spec) (s : Held (OracleSpec.State Spec)) :
    ByteArray :=
  OracleSpec.observe spec s

def linearize {Spec : Type} [OracleSpec Spec] (spec : Spec) (hist : ByteArray)
    (maxSteps : UInt64) : Option ByteArray :=
  OracleSpec.linearize spec hist maxSteps

end Styx.Oracle
