module

public import Lean
public import Styx.Oracle

public section

namespace Styx.OracleCmd

open Lean

syntax (name := styxOracle) "styx_oracle " ident " := " ident : command

macro_rules (kind := styxOracle)
  | `(styx_oracle $name := $spec) => do
    let n := name.getId.toString
    let sym (s : String) : Ident := mkIdent (Name.mkSimple s!"styx_lean_{n}_{s}")
    let decl (s : String) : Ident := mkIdent (name.getId ++ Name.mkSimple s)
    `(@[export $(sym "init")] def $(decl "init") (cfg : ByteArray) := Styx.Oracle.init $spec cfg
      @[export $(sym "step")] def $(decl "step") (s : _) (op : ByteArray) := Styx.Oracle.step $spec s op
      @[export $(sym "observe")] def $(decl "observe") (s : _) := Styx.Oracle.observe $spec s
      @[export $(sym "silent")] def $(decl "silent") (s : _) (op : ByteArray) := Styx.Oracle.silent $spec s op
      @[export $(sym "input")] def $(decl "input") (op : ByteArray) := Styx.Oracle.input $spec op
      @[export $(sym "linearize")] def $(decl "linearize") (hist : ByteArray) (maxSteps : UInt64) := Styx.Oracle.linearize $spec hist maxSteps)

end Styx.OracleCmd
