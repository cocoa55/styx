module

public import Styx.Parser
meta import Styx.Deriving
meta import Styx.Parser

@[expose] public section

namespace Chunked

open Styx Styx.Parser

def dict : List String :=
  ["0", "00", "1", "ffffffffffffffff", ";a=b", ";q=\"x y\"", "X-A: 1", "X-B:", "0\r\n\r\n",
   "GET /next HTTP/1.1\r\nHost: h\r\n\r\n", "Content-Length: 5"]

structure Msg where
  sizes : List UInt8
  ext : Bool
  trailers : UInt8
  tail : Bool
  deriving Repr, BEq, WireCodec

attribute [cpp_range(0, 2)] Msg.trailers

inductive Op where
  | decode (msg : Msg) (edits : List Edit) (cuts : UInt32)
  deriving Repr, BEq, WireCodec

cpp_range Op.decode edits (0, 3)

def hex (n : Nat) : String := String.ofList (Nat.toDigits 16 n)

def chunk (ext : Bool) (n : Nat) : List UInt8 :=
  bytes (hex n ++ (if ext then ";e=1" else "") ++ "\r\n") ++ List.replicate n 97 ++ [13, 10]

def render (m : Msg) : List UInt8 :=
  m.sizes.flatMap (fun n => chunk m.ext (n.toNat % 40 + 1)) ++ bytes "0\r\n" ++
    (List.range m.trailers.toNat).flatMap (fun i => bytes s!"X-{i}: v\r\n") ++ [13, 10] ++
    (if m.tail then bytes "GET /next HTTP/1.1\r\n\r\n" else [])

def input : Op → List UInt8
  | .decode m edits _ => mutate dict (render m) edits

instance : SpecInput Op := ⟨input⟩

def ext : Nat → List UInt8 → Step Unit
  | 0, _ => .bad
  | f + 1, s =>
    match skipWs s with
    | 59 :: r =>
      (token (skipWs r)).bind fun _ r =>
        match skipWs r with
        | 61 :: r => (match skipWs r with
            | 34 :: _ => quotedString (skipWs r)
            | r => (token r).bind fun _ r => .ok () r).bind fun _ r => ext f r
        | _ => ext f r
    | [] => .more
    | _ => .ok () s

def fieldValue : List UInt8 → Step Unit
  | [] => .more
  | 13 :: r => .ok () (13 :: r)
  | b :: r => if isFieldVchar b || isWs b then fieldValue r else .bad

def trailers : Nat → List UInt8 → Step Unit
  | 0, _ => .bad
  | f + 1, s =>
    match eol false s with
    | .ok () r => .ok () r
    | .more => .more
    | .bad =>
      (token s).bind fun _ r =>
        match r with
        | 58 :: r => (fieldValue r).bind fun _ r => (eol false r).bind fun _ r => trailers f r
        | [] => .more
        | _ => .bad

def chunks : Nat → List UInt8 → List UInt8 → Outcome
  | 0, _, _ => .bad
  | f + 1, s, acc =>
    let line := (hexBelow (2 ^ 63) s).bind fun n r => (ext (r.length + 1) r).bind fun _ r =>
      (eol false r).bind fun _ r => .ok n r
    match line with
    | .more => .incomplete
    | .bad => .bad
    | .ok n r =>
      if n == 0 then
        match trailers (r.length + 1) r with
        | .ok () rest => .ok acc rest
        | .more => .incomplete
        | .bad => .bad
      else if r.length < n then .incomplete
      else match eol false (r.drop n) with
        | .ok () r' => chunks f r' (acc ++ r.take n)
        | .more => .incomplete
        | .bad => .bad

def decode (s : List UInt8) : Outcome := chunks (s.length + 1) s []

#guard decode (bytes "4\r\nWiki\r\n5\r\npedia\r\n0\r\n\r\n") == .ok (bytes "Wikipedia") []
#guard decode (bytes "1;a=b;c=\"d e\"\r\nx\r\n0\r\nX-A: 1\r\n\r\nrest") == .ok (bytes "x") (bytes "rest")
#guard decode (bytes "0\r\n\r\n") == .ok [] []
#guard decode (bytes "1\r\nx\n0\r\n\r\n") == .bad
#guard decode (bytes "1 \r\nx\r\n0\r\n\r\n") == .bad
#guard decode (bytes "4\r\nWi") == .incomplete

def spec := Parser.spec input { strict := decode }

end Chunked
