module

public import Lean
public meta import Styx.Range

public section

namespace Styx.Range

open Lean Meta

open Elab Command in
@[command_elab cppRangeCmd] meta def elabCppRange : CommandElab := fun stx => do
  let ctorStx := stx[1]
  let field := stx[2].getId
  let (some lo, some hi) := (signedNum stx[4] stx[5], signedNum stx[7] stx[8])
    | throwError "cpp_range: expected `cpp_range Ctor field (min, max)`"
  let ctor ← liftCoreM <| realizeGlobalConstNoOverloadWithInfo ctorStx
  let env ← getEnv
  let some (.ctorInfo info) := env.find? ctor | throwError "cpp_range: `{ctor}` is not a constructor"
  let ty ← liftTermElabM <| forallTelescopeReducing info.type fun xs _ => do
    for x in xs[info.numParams:] do
      let d ← x.fvarId!.getDecl
      if d.userName == field then return some (← whnfR (← instantiateMVars d.type))
    return none
  let some ty := ty | throwError "cpp_range: `{ctor}` has no field `{field}`"
  let some tyName := ty.getAppFn.constName?
    | throwError "cpp_range: `{ctor}` field `{field}` has type `{ty}`, not a fixed-width integer or a List/Array/ByteArray"
  let some (tmin, tmax) := bounds? tyName
    | throwError "cpp_range: `{ctor}` field `{field}` has type `{ty}`, not a fixed-width integer or a List/Array/ByteArray"
  unless lo ≤ hi do throwError "cpp_range: min {lo} is greater than max {hi}"
  unless tmin ≤ lo && hi ≤ tmax do throwError "cpp_range: [{lo}, {hi}] is outside the range of `{tyName}`"
  modifyEnv (ctorRangeExt.addEntry · (ctor ++ field, lo, hi))

open Elab Command in
@[command_elab cppWeightCmd] meta def elabCppWeight : CommandElab := fun stx => do
  let ctor ← liftCoreM <| realizeGlobalConstNoOverloadWithInfo stx[1]
  let some w := stx[2].isNatLit? | throwError "cpp_weight: expected `cpp_weight Ctor weight`"
  let some (.ctorInfo info) := (← getEnv).find? ctor | throwError "cpp_weight: `{ctor}` is not a constructor"
  if [``Bool, ``Option, ``Except, ``List].contains info.induct then
    throwError "cpp_weight: `{info.induct}` is a built-in type; weight a constructor of your own type"
  if isStructure (← getEnv) info.induct then throwError "cpp_weight: `{info.induct}` has only one constructor"
  unless 1 ≤ w && w ≤ maxWeight do throwError "cpp_weight: weight {w} is not between 1 and {maxWeight}"
  modifyEnv (weightExt.addEntry · (ctor, w))

open Elab Command in
@[command_elab cppFavorCmd] meta def elabCppFavor : CommandElab := fun stx => do
  let field := stx[2].getId
  let owner ← liftCoreM <| realizeGlobalConstNoOverloadWithInfo stx[1]
  let env ← getEnv
  let ctor := if isStructure env owner then (getStructureCtor env owner).name else owner
  let some (.ctorInfo info) := env.find? ctor
    | throwError "cpp_favor: `{owner}` is not a constructor or a structure"
  let ty ← liftTermElabM <| forallTelescopeReducing info.type fun xs _ => do
    for x in xs[info.numParams:] do
      let d ← x.fvarId!.getDecl
      if d.userName == field then return some (← whnfR (← instantiateMVars d.type))
    return none
  let some ty := ty | throwError "cpp_favor: `{owner}` has no field `{field}`"
  let some (tmin, tmax) := ty.constName?.bind intBounds?
    | throwError "cpp_favor: `{owner}` field `{field}` has type `{ty}`, not a fixed-width integer"
  let mut values := #[]
  for v in stx[4].getSepArgs do
    let some n := signedNum v[0] v[1] | throwError "cpp_favor: expected `cpp_favor Ctor field [value, ...]`"
    unless tmin ≤ n && n ≤ tmax do throwError "cpp_favor: {n} is outside the range of `{ty}`"
    values := values.push n
  modifyEnv (favorExt.addEntry · ((if isStructure env info.induct then info.induct else ctor) ++ field, values.toList))

end Styx.Range
