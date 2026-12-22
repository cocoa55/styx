module

public import Lean

public section

namespace Styx.Range

open Lean Meta

syntax (name := cppRange) "cpp_range" "(" "-"? num ", " "-"? num ")" : attr

def intBounds? : Name → Option (Int × Int)
  | ``UInt8 => some (0, 2 ^ 8 - 1)
  | ``UInt16 => some (0, 2 ^ 16 - 1)
  | ``UInt32 => some (0, 2 ^ 32 - 1)
  | ``UInt64 => some (0, 2 ^ 64 - 1)
  | ``Int8 => some (-(2 ^ 7), 2 ^ 7 - 1)
  | ``Int16 => some (-(2 ^ 15), 2 ^ 15 - 1)
  | ``Int32 => some (-(2 ^ 31), 2 ^ 31 - 1)
  | ``Int64 => some (-(2 ^ 63), 2 ^ 63 - 1)
  | _ => none

def seqNames : List Name := [``List, ``Array, ``ByteArray]

def bounds? (ty : Name) : Option (Int × Int) :=
  if seqNames.contains ty then some (0, 2 ^ 32 - 1) else intBounds? ty

def signedNum (neg num : Syntax) : Option Int := do
  let n ← num.isNatLit?
  return if neg.getNumArgs > 0 then -(n : Int) else n

private def fieldType (decl : Name) : MetaM Name := do
  let some info := (← getEnv).getProjectionFnInfo? decl
    | throwError "cpp_range: `{decl}` is not a structure field"
  let ty ← forallTelescopeReducing (← getConstInfo decl).type fun _ r => do whnfR (← instantiateMVars r)
  unless info.numParams == 0 do throwError "cpp_range: `{decl}` belongs to a structure with parameters"
  match ty.getAppFn.constName? with
  | some n => if (bounds? n).isSome then return n else throwError "cpp_range: `{decl}` has type `{ty}`, not a fixed-width integer or a List/Array/ByteArray"
  | none => throwError "cpp_range: `{decl}` has type `{ty}`, not a fixed-width integer or a List/Array/ByteArray"

initialize cppRangeAttr : ParametricAttribute (Int × Int) ←
  registerParametricAttribute {
    name := `cppRange
    descr := "bounds the values of a fixed-width integer structure field, or the length of a List/Array/ByteArray field, that the C++ fuzzer generates"
    getParam := fun decl stx => do
      let (some lo, some hi) := (signedNum stx[2] stx[3], signedNum stx[5] stx[6])
        | throwError "cpp_range: expected `cpp_range(min, max)`"
      let ty ← (fieldType decl).run'
      let some (tmin, tmax) := bounds? ty | throwError "cpp_range: unsupported type"
      unless lo ≤ hi do throwError "cpp_range: min {lo} is greater than max {hi}"
      unless tmin ≤ lo && hi ≤ tmax do throwError "cpp_range: [{lo}, {hi}] is outside the range of `{ty}`"
      return (lo, hi)
  }

initialize ctorRangeExt : SimplePersistentEnvExtension (Name × Int × Int) (NameMap (Int × Int)) ←
  registerSimplePersistentEnvExtension {
    addEntryFn := fun m (n, b) => m.insert n b
    addImportedFn := fun ess => ess.foldl (fun m es => es.foldl (fun m (n, b) => m.insert n b) m) {}
  }

syntax (name := cppRangeCmd) "cpp_range " ident ppSpace ident " (" "-"? num ", " "-"? num ")" : command

def get? (env : Environment) (field : Name) : Option (Int × Int) :=
  match cppRangeAttr.getParam? env field with
  | some b => some b
  | none => (ctorRangeExt.getState env).find? field

initialize weightExt : SimplePersistentEnvExtension (Name × Nat) (NameMap Nat) ←
  registerSimplePersistentEnvExtension {
    addEntryFn := fun m (n, w) => m.insert n w
    addImportedFn := fun ess => ess.foldl (fun m es => es.foldl (fun m (n, w) => m.insert n w) m) {}
  }

initialize favorExt : SimplePersistentEnvExtension (Name × List Int) (NameMap (List Int)) ←
  registerSimplePersistentEnvExtension {
    addEntryFn := fun m (n, vs) => m.insert n vs
    addImportedFn := fun ess => ess.foldl (fun m es => es.foldl (fun m (n, vs) => m.insert n vs) m) {}
  }

def maxWeight : Nat := 1000

syntax (name := cppWeightCmd) "cpp_weight " ident ppSpace num : command

syntax favored := "-"? num

syntax (name := cppFavorCmd) "cpp_favor " ident ppSpace ident " [" favored,+ "]" : command

def weight? (env : Environment) (ctor : Name) : Option Nat := (weightExt.getState env).find? ctor

def favored? (env : Environment) (field : Name) : Option (List Int) := (favorExt.getState env).find? field

end Styx.Range
