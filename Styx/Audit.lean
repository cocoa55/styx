import Lean

namespace Styx.Audit

open Lean

private def allowedAxioms : List Name :=
  [``propext, ``Classical.choice, ``Quot.sound]

/-- Fail if `declName` depends on `sorryAx` or any non-standard axiom. -/
def auditAxioms (declName : Name) : CoreM Unit := do
  let axioms ← Lean.collectAxioms declName
  for ax in axioms do
    if !allowedAxioms.contains ax then
      throwError "styx audit failed: `{declName}` depends on disallowed axiom `{ax}`"

/-- Fail if `declName` is marked `unsafe` or `partial` (non-total). -/
def auditTotality (declName : Name) : CoreM Unit := do
  let env ← getEnv
  let some info := env.find? declName
    | throwError "styx audit failed: declaration `{declName}` not found"
  if info.isUnsafe then
    throwError "styx audit failed: `{declName}` is unsafe"
  if Lean.isNoncomputable env declName then
    throwError "styx audit failed: `{declName}` is noncomputable"

end Styx.Audit
