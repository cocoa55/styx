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
      if d.userName == field then return some (← instantiateMVars d.type)
    return none
  let some ty := ty | throwError "cpp_range: `{ctor}` has no field `{field}`"
  let some tyName := ty.getAppFn.constName?
    | throwError "cpp_range: `{ctor}` field `{field}` has type `{ty}`, not a fixed-width integer or a List/Array/ByteArray"
  let some (tmin, tmax) := bounds? tyName
    | throwError "cpp_range: `{ctor}` field `{field}` has type `{ty}`, not a fixed-width integer or a List/Array/ByteArray"
  unless lo ≤ hi do throwError "cpp_range: min {lo} is greater than max {hi}"
  unless tmin ≤ lo && hi ≤ tmax do throwError "cpp_range: [{lo}, {hi}] is outside the range of `{tyName}`"
  modifyEnv (ctorRangeExt.addEntry · (ctor ++ field, lo, hi))

end Styx.Range
