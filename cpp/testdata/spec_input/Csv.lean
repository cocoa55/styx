module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Csv

open Styx

structure Config where
  unit : Bool
  deriving Repr, BEq, WireCodec

structure Op where
  xs : List UInt8
  deriving Repr, BEq, WireCodec

def digits (n : Nat) : List UInt8 :=
  (Nat.toDigits 10 n).map fun c => c.toNat.toUInt8

def line (xs : List UInt8) : List UInt8 :=
  List.intercalate [44] (xs.map fun x => digits x.toNat)

instance : SpecInput Op := ⟨fun op => line op.xs⟩

def sum (xs : List UInt8) : UInt32 :=
  xs.foldl (fun acc x => acc + x.toUInt32) 0

def spec : Styx.StateMachineSpec Config Unit Op UInt32 Unit Unit where
  init      := fun _ => .ok ()
  step      := fun s op => (s, sum op.xs)
  observe   := fun _ => ()
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_step  := fun _ _ _ => trivial
  init_ok   := ⟨{ unit := false }, _, rfl⟩

end Csv
