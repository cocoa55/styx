import Lean

namespace Styx.Audit

open Lean Elab Command

def allowedAxioms : List Name :=
  [``propext, ``Classical.choice, ``Quot.sound]

def auditAxioms (declName : Name) : CoreM Unit := do
  for ax in ← collectAxioms declName do
    unless allowedAxioms.contains ax do
      throwError "styx audit failed: `{declName}` depends on disallowed axiom `{ax}`"

private def isStdlib (m : Name) : Bool :=
  (`Init).isPrefixOf m || (`Std).isPrefixOf m || (`Lean).isPrefixOf m || (`Lake).isPrefixOf m

private def isLocal (env : Environment) (n : Name) : Bool :=
  match env.getModuleIdxFor? n with
  | none => true
  | some idx => match env.header.moduleNames[idx.toNat]? with
    | some m => !isStdlib m
    | none => false

private def checkConst (env : Environment) (root n : Name) (ci : ConstantInfo) : CoreM Unit := do
  let fail (why : String) : CoreM Unit :=
    throwError "styx audit failed: `{root}` reaches `{n}`, which is {why}"
  if ci.isUnsafe then fail "unsafe"
  if let .opaqueInfo _ := ci then
    if (env.find? (n ++ `_unsafe_rec)).isSome then fail "partial" else fail "opaque"
  if ci.isPartial then fail "partial"
  if isNoncomputable env n then fail "noncomputable"
  if (Compiler.getImplementedBy? env n).isSome then
    unless n.isStr && n.getString! == "ctorIdx" do
      fail "implemented_by"
  if isExtern env n then fail "extern"

def auditTotality (declName : Name) : CoreM Unit := do
  let env ← getEnv
  let mut seen : NameSet := {}
  let mut todo := #[declName]
  while h : 0 < todo.size do
    let n := todo[todo.size - 1]
    todo := todo.pop
    if seen.contains n || !isLocal env n then continue
    seen := seen.insert n
    let some ci := env.find? n
      | throwError "styx audit failed: declaration `{n}` not found"
    checkConst env declName n ci
    todo := todo ++ ci.getUsedConstantsAsSet.toArray

def audit (declName : Name) : CoreM Unit := do
  auditAxioms declName
  auditTotality declName

syntax (name := styxAudit) "#styx_audit " ident : command

@[command_elab styxAudit]
def elabStyxAudit : CommandElab
  | `(#styx_audit $id:ident) => do
    let n ← liftCoreM <| realizeGlobalConstNoOverloadWithInfo id
    liftCoreM <| audit n
  | _ => throwUnsupportedSyntax

end Styx.Audit
