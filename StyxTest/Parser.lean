import Styx

namespace StyxTest.Parser

open Styx Styx.Parser

def dict : List String := ["Host", "0"]

#guard mutate dict (bytes "a:b\r\nc:d\r\n") [.insert .colon 1 .sp] == bytes "a:b\r\nc :d\r\n"
#guard mutate dict (bytes "a:b\r\n") [.replace .lineEnd 0 .lf] == bytes "a:b\n\n"
#guard mutate dict (bytes "ab\r\ncd") [.insert .lineStart 1 (.word 0)] == bytes "ab\r\nHostcd"
#guard mutate dict (bytes "abc") [.delete .any 1 0] == bytes "ac"
#guard mutate dict (bytes "abc") [.dup .any 0 1] == bytes "ababc"
#guard mutate dict (bytes "abc") [.insert .semi 0 .nul] == bytes "abc" ++ [0]
#guard mutate [] (bytes "x") [.insert .any 0 (.word 3)] == bytes "x"
#guard hexBelow 256 (bytes "ff;") == .ok 255 (bytes ";")
#guard hexBelow 256 (bytes "100") == .bad
#guard hexBelow 256 (bytes "0000ff") == .more
#guard decBelow 1000 (bytes "") == .more
#guard token (bytes "Host: x") == .ok (bytes "Host") (bytes ": x")
#guard token (bytes ":x") == .bad
#guard quotedString (bytes "\"a\\\"b\" r") == .ok () (bytes " r")
#guard eol false (bytes "\n") == .bad
#guard eol true (bytes "\nx") == .ok () (bytes "x")

def exact (s : List UInt8) : Outcome := if s == bytes "ok" then .ok s [] else .bad
def loose (s : List UInt8) : Outcome := if s == bytes "ok" || s == bytes "OK" then .ok s [] else .bad

#guard ({ strict := exact } : Rules).allows (bytes "ok") (.ok (bytes "ok") [])
#guard !({ strict := exact } : Rules).allows (bytes "ok") .bad
#guard ({ strict := exact, mayReject := true } : Rules).allows (bytes "ok") .bad
#guard !({ strict := exact } : Rules).allows (bytes "OK") (.ok (bytes "OK") [])
#guard ({ strict := exact, lenient := loose } : Rules).allows (bytes "OK") (.ok (bytes "OK") [])
#guard ({ strict := exact, lenient := loose } : Rules).allows (bytes "OK") .bad
#guard !({ strict := exact } : Rules).allows (bytes "zz") .incomplete
#guard ({ strict := fun _ => .incomplete } : Rules).allows (bytes "zz") .incomplete
#guard !({ strict := fun s => .ok s [] } : Rules).allows (bytes "zz") .incomplete

end StyxTest.Parser
