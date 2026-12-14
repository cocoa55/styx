module

public import Lean
public import Styx.WireCodec
public import Styx.Range
public import Styx.RangeCmd

public section

namespace Styx.Deriving

open Lean Elab Command Meta

private def fieldIdents (n : Nat) : Array Ident :=
  (Array.range n).map fun j => mkIdent (Name.mkSimple s!"x{j}")

private def encodeFields (xs : Array Ident) : CommandElabM Term := do
  if h : 0 < xs.size then
    let mut acc ← `(Styx.WireCodec.encode $(xs[xs.size - 1]))
    for x in xs.pop.reverse do
      acc ← `(Styx.WireCodec.encode $x ++ $acc)
    return acc
  else
    `([])

private def decodeFields (ctor : Name) (xs : Array Ident) (bs : Ident) : CommandElabM Term := do
  let mut acc ← `(Except.ok (@$(mkCIdent ctor) $xs*, $bs))
  for x in xs.reverse do
    acc ← `(Styx.WireCodec.bindDec (Styx.WireCodec.decode $bs) fun $x $bs => $acc)
  return acc

def mkWireCodecInstance (declName : Name) : CommandElabM Unit := do
  let env ← getEnv
  let some (.inductInfo ind) := env.find? declName
    | throwError "deriving WireCodec: `{declName}` is not an inductive type"
  unless ind.numParams == 0 && ind.numIndices == 0 do
    throwError "deriving WireCodec: `{declName}` must have no parameters or indices"
  if ind.isRec || ind.isNested then
    throwError "deriving WireCodec: `{declName}` must not be recursive"
  unless ind.ctors.length ≤ 256 do
    throwError "deriving WireCodec: `{declName}` has more than 256 constructors"
  let tagged := !(isStructure env declName)
  let tyId := mkCIdent declName
  let encName := mkIdent (`_root_ ++ declName ++ `wireEncode)
  let decName := mkIdent (`_root_ ++ declName ++ `wireDecode)
  let thmName := mkIdent (`_root_ ++ declName ++ `wire_roundtrip)
  let bs := mkIdent `bs
  let mut encAlts : Array (TSyntax ``Lean.Parser.Term.matchAlt) := #[]
  let mut decBody ← `(Except.error s!"invalid {$(quote declName.toString)} tag: {t}")
  let ctorInfos ← ind.ctors.toArray.mapM fun c => do
    let some (.ctorInfo ci) := env.find? c | throwError "deriving WireCodec: missing constructor `{c}`"
    return ci
  liftTermElabM do
    for ci in ctorInfos do
      forallTelescopeReducing ci.type fun args _ => do
        for arg in args[ind.numParams:] do
          let ty ← inferType arg
          let cls ← mkAppM ``Styx.WireCodec #[ty]
          if (← trySynthInstance cls) matches .some _ then pure ()
          else throwError "deriving WireCodec: field type `{ty}` of `{ci.name}` has no WireCodec instance"
  for ci in ctorInfos do
    let xs := fieldIdents ci.numFields
    let payload ← encodeFields xs
    let tag := Syntax.mkNumLit (toString ci.cidx)
    let rhs ← if tagged then `(($tag : UInt8) :: $payload) else pure payload
    encAlts := encAlts.push (← `(Lean.Parser.Term.matchAltExpr| | @$(mkCIdent ci.name) $xs* => $rhs))
  for ci in ctorInfos.reverse do
    let xs := fieldIdents ci.numFields
    let tag := Syntax.mkNumLit (toString ci.cidx)
    let dec ← decodeFields ci.name xs bs
    decBody ← `(if t = ($tag : UInt8) then $dec else $decBody)
  let decTerm ← if tagged then
      `(Styx.WireCodec.bindDec (Styx.WireCodec.decodeTag $bs) fun t $bs => $decBody)
    else
      decodeFields ctorInfos[0]!.name (fieldIdents ctorInfos[0]!.numFields) bs
  elabCommand (← `(def $encName : $tyId → List UInt8 $encAlts:matchAlt*))
  elabCommand (← `(def $decName ($bs : List UInt8) : Styx.Decoded $tyId := $decTerm))
  elabCommand (← `(theorem $thmName (x : $tyId) (rest : List UInt8) :
      $decName ($encName x ++ rest) = Except.ok (x, rest) := by
    cases x <;> simp [$encName:ident, $decName:ident, List.append_assoc]))
  elabCommand (← `(instance : Styx.WireCodec $tyId := ⟨$encName, $decName, $thmName⟩))

def mkWireCodecHandler (declNames : Array Name) : CommandElabM Bool := do
  for n in declNames do
    mkWireCodecInstance n
  return true

initialize registerDerivingHandler ``Styx.WireCodec mkWireCodecHandler

end Styx.Deriving
