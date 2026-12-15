module

public import Styx.Spec
public import Std.Data.HashMap

@[expose] public section

namespace Styx.Linearize

open WireCodec

class StateEq? (State : Type) where
  eq? : Option (State → State → Bool)

instance (priority := low) {State : Type} : StateEq? State := ⟨none⟩

instance {State : Type} [BEq State] : StateEq? State := ⟨some (· == ·)⟩

class StateHash? (State : Type) where
  hash? : Option (State → UInt64)

instance (priority := low) {State : Type} : StateHash? State := ⟨none⟩

instance {State : Type} [Hashable State] : StateHash? State := ⟨some hash⟩

structure OpRef where
  tid : Nat
  seq : Nat
  deriving Repr, BEq, DecidableEq

structure RecordedOp (Op Response : Type) where
  invTs : UInt64
  retTs : UInt64
  op    : Op
  resp  : Response
  deriving Repr, BEq

inductive InitOutcome (Op Response Observable InitErr : Type) where
  | rejected (err : InitErr)
  | started (initObs : Observable) (threads : Array (Array (RecordedOp Op Response))) (finalObs : Observable)
  deriving BEq

structure History (Config Op Response Observable InitErr : Type) where
  config  : Config
  outcome : InitOutcome Op Response Observable InitErr
  deriving BEq

structure ReadyFailure (Op Response : Type) where
  tid      : Nat
  seq      : Nat
  op       : Op
  actual   : Response
  expected : Option Response
  deriving BEq

inductive FailureDetail (Op Response Observable InitErr : Type) where
  | initRejectedMismatch (specErr : InitErr) (implErr : InitErr)
  | initExpectedReject (specErr : InitErr) (implObs : Observable)
  | initUnexpectedReject (specObs : Observable) (implErr : InitErr)
  | initObsMismatch (specObs : Observable) (implObs : Observable)
  | stuckAtFrontier (prefixOps : Array OpRef) (obsAtPrefix : Observable) (ready : Array (ReadyFailure Op Response))
  | quiescentObserveMismatch (witness : Array OpRef) (expectedObs : Observable) (actualObs : Observable)
  deriving BEq

structure UnknownDetail (Observable : Type) where
  maxSteps      : Nat
  stepsExecuted : Nat
  statesVisited : Nat
  totalOps      : Nat
  hasStateEq    : Bool
  hasStateHash  : Bool
  bestPrefix    : Array OpRef
  obsAtPrefix   : Observable
  deriving BEq

inductive Verdict (Op Response Observable InitErr : Type) where
  | linearizable (witness : Array OpRef)
  | nonLinearizable (detail : FailureDetail Op Response Observable InitErr)
  | unknown (detail : UnknownDetail Observable)
  | malformedHistory (reason : String)
  deriving BEq

def threadWellFormed {Op Response : Type} (ops : Array (RecordedOp Op Response)) : Bool :=
  Id.run do
    for i in [0:ops.size] do
      if let some e := ops[i]? then
        if e.invTs > e.retTs then
          return false
        if let some nxt := ops[i + 1]? then
          if e.retTs > nxt.invTs then
            return false
    return true

def wellFormed {Op Response : Type} (threads : Array (Array (RecordedOp Op Response))) : Bool :=
  threads.all threadWellFormed

def totalOps {Op Response : Type} (threads : Array (Array (RecordedOp Op Response))) : Nat :=
  threads.foldl (fun acc t => acc + t.size) 0

def minRemainingRet {Op Response : Type} (threads : Array (Array (RecordedOp Op Response)))
    (pos : Array Nat) : Option UInt64 :=
  Id.run do
    let mut best : Option UInt64 := none
    for t in [0:threads.size] do
      let p := pos.getD t 0
      if let some ops := threads[t]? then
        if let some e := ops[p]? then
          let r := e.retTs
          best := match best with
            | none => some r
            | some b => some (if r < b then r else b)
    return best

def hashPos (pos : Array Nat) : UInt64 :=
  pos.foldl (fun h p => mixHash h (hash p)) 0x9e3779b97f4a7c15

def hashBytes (bs : List UInt8) : UInt64 :=
  bs.foldl (fun h b => (h ^^^ b.toUInt64) * 0x100000001b3) 0xcbf29ce484222325

def stepWitness {State Op Response : Type}
    (tryStep : State → Op → Response → Option State)
    (threads : Array (Array (RecordedOp Op Response)))
    (pos : Array Nat) (state : State) : List OpRef → Option (Array Nat × State)
  | [] => some (pos, state)
  | ref :: rest =>
    if hT : ref.tid < threads.size ∧ ref.tid < pos.size then
      let ops := threads[ref.tid]'(hT.1)
      let p := pos[ref.tid]'(hT.2)
      if hS : p = ref.seq ∧ ref.seq < ops.size then
        let e := ops[ref.seq]'(hS.2)
        match minRemainingRet threads pos with
        | none => none
        | some minRet =>
          if e.invTs ≤ minRet then
            match tryStep state e.op e.resp with
            | none => none
            | some state' => stepWitness tryStep threads (pos.set ref.tid (p + 1) hT.2) state' rest
          else
            none
      else
        none
    else
      none

def allConsumed {Op Response : Type} (threads : Array (Array (RecordedOp Op Response)))
    (pos : Array Nat) : Bool :=
  Id.run do
    if pos.size != threads.size then return false
    for t in [0:threads.size] do
      if pos.getD t 0 != (threads[t]?.map (·.size)).getD 0 then return false
    return true

def validWitness {Config State Op Response Observable InitErr : Type}
    [WireCodec Observable] [WireCodec InitErr]
    (init : Config → Except InitErr State)
    (tryStep : State → Op → Response → Option State)
    (observe : State → Observable)
    (hist : History Config Op Response Observable InitErr)
    (witness : Array OpRef) : Bool :=
  match hist.outcome with
  | .rejected implErr =>
    match init hist.config with
    | .error specErr => encode specErr == encode implErr && witness.isEmpty
    | .ok _ => false
  | .started initObs threads finalObs =>
    if !wellFormed threads then false
    else
      match init hist.config with
      | .error _ => false
      | .ok s0 =>
        if encode (observe s0) != encode initObs then false
        else
          let pos0 := Array.replicate threads.size 0
          match stepWitness tryStep threads pos0 s0 witness.toList with
          | none => false
          | some (posF, sF) =>
            allConsumed threads posF && encode (observe sF) == encode finalObs

structure SearchFrame (State : Type) where
  chosenTid : Nat
  resumeTid : Nat
  prevState : State

def collectReadyFailures {State Op Response : Type}
    (expectedOf : State → Op → Option Response)
    (threads : Array (Array (RecordedOp Op Response)))
    (pos : Array Nat) (state : State) : Array (ReadyFailure Op Response) :=
  Id.run do
    let some minRet := minRemainingRet threads pos | return #[]
    let mut out : Array (ReadyFailure Op Response) := #[]
    for t in [0:threads.size] do
      let p := pos.getD t 0
      if let some ops := threads[t]? then
        if let some e := ops[p]? then
          if e.invTs ≤ minRet then
            out := out.push { tid := t, seq := p, op := e.op, actual := e.resp, expected := expectedOf state e.op }
    return out

def bucketContains {State : Type} (eqFn : State → State → Bool)
    (bucket : Array (Array Nat × State)) (pos : Array Nat) (s : State) : Bool :=
  bucket.any fun (p, st) => p == pos && eqFn st s

def searchWgl {State Op Response Observable InitErr : Type}
    [WireCodec Observable] [StateEq? State] [StateHash? State]
    (tryStep : State → Op → Response → Option State)
    (expectedOf : State → Op → Option Response)
    (observe : State → Observable)
    (s0 : State)
    (threads : Array (Array (RecordedOp Op Response)))
    (finalObs : Observable)
    (maxSteps : Nat) : Verdict Op Response Observable InitErr :=
  Id.run do
    let nThreads := threads.size
    let total := totalOps threads
    let finalObsBytes := encode finalObs
    if total == 0 then
      let curObs := observe s0
      if encode curObs == finalObsBytes then
        return .linearizable #[]
      return .nonLinearizable (.quiescentObserveMismatch #[] curObs finalObs)
    let eqOpt := StateEq?.eq? (State := State)
    let hashFn : State → UInt64 :=
      match StateHash?.hash? (State := State) with
      | some f => f
      | none => fun st => hashBytes (encode (observe st))
    let mut pos := Array.replicate nThreads 0
    let mut curState := s0
    let mut prefixOps : Array OpRef := #[]
    let mut stack : Array (SearchFrame State) := #[]
    let mut nextTid : Nat := 0
    let mut visited : Std.HashMap UInt64 (Array (Array Nat × State)) := {}
    let mut statesVisited : Nat := 0
    let mut hasBest := false
    let mut bestPrefix : Array OpRef := #[]
    let mut bestObs : Observable := observe s0
    let mut bestPos : Array Nat := pos
    let mut bestState : State := s0
    let mut bestQuiescent : Option (Array OpRef × Observable) := none
    let mut stepsExecuted : Nat := 0
    for _ in [0:maxSteps] do
      stepsExecuted := stepsExecuted + 1
      let mut advanced := false
      if nextTid < nThreads then
        let some minRet := minRemainingRet threads pos | return .malformedHistory "no remaining op"
        for t in [nextTid:nThreads] do
          let p := pos.getD t 0
          if let some ops := threads[t]? then
            if let some e := ops[p]? then
              if e.invTs ≤ minRet then
                match tryStep curState e.op e.resp with
                | none => pure ()
                | some nextState =>
                  let pos' := pos.set! t (p + 1)
                  let mut seen := false
                  match eqOpt with
                  | none => pure ()
                  | some eqFn =>
                    let key := mixHash (hashPos pos') (hashFn nextState)
                    match visited.get? key with
                    | some bucket =>
                      if bucketContains eqFn bucket pos' nextState then
                        seen := true
                      else
                        visited := visited.alter key fun opt => some ((opt.getD #[]).push (pos', nextState))
                        statesVisited := statesVisited + 1
                    | none =>
                      visited := visited.insert key #[(pos', nextState)]
                      statesVisited := statesVisited + 1
                  if !seen then
                    let nextPrefix := prefixOps.push { tid := t, seq := p }
                    if nextPrefix.size == total then
                      let curObs := observe nextState
                      if encode curObs == finalObsBytes then
                        return .linearizable nextPrefix
                      if bestQuiescent.isNone then
                        bestQuiescent := some (nextPrefix, curObs)
                      if !hasBest || nextPrefix.size > bestPrefix.size then
                        hasBest := true
                        bestPrefix := nextPrefix
                        bestObs := curObs
                        bestPos := pos'
                        bestState := nextState
                    else
                      stack := stack.push { chosenTid := t, resumeTid := t + 1, prevState := curState }
                      pos := pos'
                      curState := nextState
                      prefixOps := nextPrefix
                      nextTid := 0
                      advanced := true
                      break
      if !advanced then
        if !hasBest || prefixOps.size > bestPrefix.size then
          hasBest := true
          bestPrefix := prefixOps
          bestObs := observe curState
          bestPos := pos
          bestState := curState
        match stack.back? with
        | none =>
          match bestQuiescent with
          | some (w, expObs) =>
            return .nonLinearizable (.quiescentObserveMismatch w expObs finalObs)
          | none =>
            let ready := collectReadyFailures expectedOf threads bestPos bestState
            return .nonLinearizable (.stuckAtFrontier bestPrefix bestObs ready)
        | some f =>
          stack := stack.pop
          pos := pos.set! f.chosenTid (pos.getD f.chosenTid 0 - 1)
          curState := f.prevState
          prefixOps := prefixOps.pop
          nextTid := f.resumeTid
    if !hasBest || prefixOps.size > bestPrefix.size then
      bestPrefix := prefixOps
      bestObs := observe curState
    if let some (w, expObs) := bestQuiescent then
      if w.size >= bestPrefix.size then
        bestPrefix := w
        bestObs := expObs
    return .unknown {
      maxSteps
      stepsExecuted
      statesVisited
      totalOps := total
      hasStateEq := eqOpt.isSome
      hasStateHash := (StateHash?.hash? (State := State)).isSome
      bestPrefix
      obsAtPrefix := bestObs
    }

def checkHistoryCore {Config State Op Response Observable InitErr : Type}
    [WireCodec Observable] [WireCodec InitErr] [StateEq? State] [StateHash? State]
    (init : Config → Except InitErr State)
    (tryStep : State → Op → Response → Option State)
    (expectedOf : State → Op → Option Response)
    (observe : State → Observable)
    (hist : History Config Op Response Observable InitErr)
    (maxSteps : Nat) : Verdict Op Response Observable InitErr :=
  match hist.outcome with
  | .rejected implErr =>
    match init hist.config with
    | .error specErr =>
      if encode specErr == encode implErr then
        if validWitness init tryStep observe hist #[] then .linearizable #[]
        else .malformedHistory "internal witness check failed"
      else .nonLinearizable (.initRejectedMismatch specErr implErr)
    | .ok s0 =>
      .nonLinearizable (.initUnexpectedReject (observe s0) implErr)
  | .started initObs threads finalObs =>
    if !wellFormed threads then
      .malformedHistory "timestamps violate invTs <= retTs or intra-thread monotonicity"
    else
      match init hist.config with
      | .error specErr =>
        .nonLinearizable (.initExpectedReject specErr initObs)
      | .ok s0 =>
        let specObs := observe s0
        if encode specObs != encode initObs then
          .nonLinearizable (.initObsMismatch specObs initObs)
        else
          match searchWgl tryStep expectedOf observe s0 threads finalObs maxSteps with
          | .linearizable w =>
            if validWitness init tryStep observe hist w then .linearizable w
            else .malformedHistory "internal witness check failed"
          | .nonLinearizable d => .nonLinearizable d
          | .unknown detail => .unknown detail
          | .malformedHistory r => .malformedHistory r

theorem checkHistoryCore_sound {Config State Op Response Observable InitErr : Type}
    [WireCodec Observable] [WireCodec InitErr] [StateEq? State] [StateHash? State]
    (init : Config → Except InitErr State)
    (tryStep : State → Op → Response → Option State)
    (expectedOf : State → Op → Option Response)
    (observe : State → Observable)
    (hist : History Config Op Response Observable InitErr)
    (maxSteps : Nat)
    (w : Array OpRef)
    (h : checkHistoryCore init tryStep expectedOf observe hist maxSteps = .linearizable w) :
    validWitness init tryStep observe hist w = true := by
  unfold checkHistoryCore at h
  split at h
  · split at h
    · split at h
      · split at h
        · cases h; assumption
        · cases h
      · cases h
    · cases h
  · split at h
    · cases h
    · split at h
      · cases h
      · dsimp only at h
        split at h
        · cases h
        · split at h
          · split at h
            · cases h; assumption
            · cases h
          · cases h
          · cases h
          · cases h

def checkHistory {Config State Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [StateEq? State] [StateHash? State]
    (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (hist : History Config Op Response Observable InitErr)
    (maxSteps : Nat := 200000) : Verdict Op Response Observable InitErr :=
  checkHistoryCore
    spec.init
    (fun s op resp =>
      let (s', r) := spec.step s op
      if encode r == encode resp then some s' else none)
    (fun s op => some (spec.step s op).2)
    spec.observe
    hist
    maxSteps

theorem checkHistory_sound {Config State Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [StateEq? State] [StateHash? State]
    (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (hist : History Config Op Response Observable InitErr)
    (maxSteps : Nat)
    (w : Array OpRef)
    (h : checkHistory spec hist maxSteps = .linearizable w) :
    validWitness spec.init
      (fun s op resp =>
        let (s', r) := spec.step s op
        if encode r == encode resp then some s' else none)
      spec.observe hist w = true :=
  checkHistoryCore_sound _ _ _ _ hist maxSteps w h

def checkHistoryRelational {Config State Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [StateEq? State] [StateHash? State]
    (spec : RelationalSpec Config State Op Response Observable InitErr)
    (hist : History Config Op Response Observable InitErr)
    (maxSteps : Nat := 200000) : Verdict Op Response Observable InitErr :=
  checkHistoryCore
    spec.init
    spec.check
    (fun _ _ => none)
    spec.observe
    hist
    maxSteps

theorem checkHistoryRelational_sound {Config State Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [StateEq? State] [StateHash? State]
    (spec : RelationalSpec Config State Op Response Observable InitErr)
    (hist : History Config Op Response Observable InitErr)
    (maxSteps : Nat)
    (w : Array OpRef)
    (h : checkHistoryRelational spec hist maxSteps = .linearizable w) :
    validWitness spec.init spec.check spec.observe hist w = true :=
  checkHistoryCore_sound _ _ _ _ hist maxSteps w h

def hasAtLeast {α : Type} : Nat → List α → Bool
  | 0, _ => true
  | _ + 1, [] => false
  | n + 1, _ :: rest => hasAtLeast n rest

theorem hasAtLeast_iff_le_length {α : Type} : ∀ (n : Nat) (xs : List α),
    hasAtLeast n xs = true ↔ n ≤ xs.length
  | 0, _ => by simp [hasAtLeast]
  | n + 1, [] => by simp [hasAtLeast]
  | n + 1, _ :: xs => by
    simp only [hasAtLeast, List.length_cons, hasAtLeast_iff_le_length n xs]
    omega

def encodeRecordedOp {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (e : RecordedOp Op Response) : List UInt8 :=
  encode e.invTs ++ encode e.retTs ++ encode e.op ++ encode e.resp

def decodeRecordedOp {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (bs : List UInt8) : Except String (RecordedOp Op Response × List UInt8) := do
  let (invTs, r1) ← decode (α := UInt64) bs
  let (retTs, r2) ← decode (α := UInt64) r1
  let (op, r3) ← decode (α := Op) r2
  let (resp, r4) ← decode (α := Response) r3
  return ({ invTs, retTs, op, resp }, r4)

theorem encodeLE_length : ∀ (k n : Nat), (encodeLE k n).length = k
  | 0, _ => rfl
  | k + 1, n => by simp [encodeLE, encodeLE_length k]

theorem encodeRecordedOp_length_ge {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (e : RecordedOp Op Response) : 16 ≤ (encodeRecordedOp e).length := by
  simp only [encodeRecordedOp, List.length_append]
  have h1 : (encode e.invTs).length = 8 := encodeLE_length 8 e.invTs.toNat
  have h2 : (encode e.retTs).length = 8 := encodeLE_length 8 e.retTs.toNat
  omega

theorem decodeRecordedOp_encodeRecordedOp {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (e : RecordedOp Op Response) (rest : List UInt8) :
    decodeRecordedOp (encodeRecordedOp e ++ rest) = .ok (e, rest) := by
  unfold decodeRecordedOp encodeRecordedOp
  simp only [List.append_assoc, bind, Except.bind, pure, Except.pure,
    WireCodec.roundtrip]

def decodeMany {α : Type} (dec : List UInt8 → Except String (α × List UInt8)) :
    Nat → List UInt8 → Array α → Except String (Array α × List UInt8)
  | 0, bs, acc => .ok (acc, bs)
  | n + 1, bs, acc => do
    let (x, rest) ← dec bs
    decodeMany dec n rest (acc.push x)

theorem decodeMany_flatMap {α : Type}
    (enc : α → List UInt8)
    (dec : List UInt8 → Except String (α × List UInt8))
    (hrt : ∀ x rest, dec (enc x ++ rest) = .ok (x, rest)) :
    ∀ (xs : List α) (acc : Array α) (rest : List UInt8),
      decodeMany dec xs.length (xs.flatMap enc ++ rest) acc = .ok (acc ++ xs.toArray, rest)
  | [], acc, rest => by simp [decodeMany]
  | x :: xs, acc, rest => by
    simp only [List.length_cons, List.flatMap_cons, List.append_assoc, decodeMany, bind, Except.bind, hrt]
    rw [decodeMany_flatMap enc dec hrt xs (acc.push x) rest]
    congr 1
    apply Prod.ext
    · apply Array.ext'
      simp
    · rfl

theorem flatMap_length_ge {α β : Type} (f : α → List β) (k : Nat)
    (hf : ∀ x, k ≤ (f x).length) : ∀ xs : List α, xs.length * k ≤ (xs.flatMap f).length
  | [] => by simp
  | x :: xs => by
    simp only [List.length_cons, List.flatMap_cons, List.length_append]
    have hx := hf x
    have hxs := flatMap_length_ge f k hf xs
    rw [Nat.add_mul, Nat.one_mul]
    omega

def encodeThread {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (ops : Array (RecordedOp Op Response)) : List UInt8 :=
  encode (UInt32.ofNat ops.size) ++ ops.toList.flatMap encodeRecordedOp

def decodeThread {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (bs : List UInt8) : Except String (Array (RecordedOp Op Response) × List UInt8) := do
  let (cnt, r1) ← decode (α := UInt32) bs
  if !hasAtLeast (cnt.toNat * 16) r1 then .error "truncated thread op list"
  else decodeMany decodeRecordedOp cnt.toNat r1 #[]

theorem encodeThread_length_ge {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (ops : Array (RecordedOp Op Response)) : 4 ≤ (encodeThread ops).length := by
  simp only [encodeThread, List.length_append]
  have h1 : (encode (UInt32.ofNat ops.size)).length = 4 := encodeLE_length 4 (UInt32.ofNat ops.size).toNat
  omega

theorem decodeThread_encodeThread {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (ops : Array (RecordedOp Op Response)) (rest : List UInt8)
    (hsize : ops.size < UInt32.size) :
    decodeThread (encodeThread ops ++ rest) = .ok (ops, rest) := by
  unfold decodeThread encodeThread
  rw [List.append_assoc]
  simp only [bind, Except.bind, WireCodec.roundtrip]
  have hnat : (UInt32.ofNat ops.size).toNat = ops.size := by
    simp [Nat.mod_eq_of_lt hsize]
  rw [hnat]
  have hlen : ops.size * 16 ≤ (ops.toList.flatMap encodeRecordedOp ++ rest).length := by
    rw [List.length_append]
    have h1 := flatMap_length_ge (encodeRecordedOp (Op := Op) (Response := Response)) 16
      encodeRecordedOp_length_ge ops.toList
    simp only [Array.length_toList] at h1
    omega
  have hhas : hasAtLeast (ops.size * 16) (ops.toList.flatMap encodeRecordedOp ++ rest) = true :=
    (hasAtLeast_iff_le_length _ _).mpr hlen
  simp only [hhas, Bool.not_true, Bool.false_eq_true, ↓reduceIte]
  have hdm := decodeMany_flatMap (encodeRecordedOp (Op := Op) (Response := Response))
    decodeRecordedOp decodeRecordedOp_encodeRecordedOp ops.toList #[] rest
  simp only [Array.length_toList, Array.empty_append, Array.toArray_toList] at hdm
  exact hdm

def encodeHistory {Config Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    (h : History Config Op Response Observable InitErr) : List UInt8 :=
  encode h.config ++
    match h.outcome with
    | .rejected err => 1 :: encode err
    | .started initObs threads finalObs =>
      0 :: encode initObs ++ encode (UInt32.ofNat threads.size) ++
        threads.toList.flatMap encodeThread ++ encode finalObs

def decodeHistory {Config Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    (bs : List UInt8) : Except String (History Config Op Response Observable InitErr) := do
  let (cfg, r1) ← decode (α := Config) bs
  match r1 with
  | 1 :: r2 =>
    let (err, tail) ← decode (α := InitErr) r2
    if !tail.isEmpty then .error "trailing bytes in rejected history"
    else .ok { config := cfg, outcome := .rejected err }
  | 0 :: r2 =>
    let (initObs, r3) ← decode (α := Observable) r2
    let (nThreads, r4) ← decode (α := UInt32) r3
    if !hasAtLeast (nThreads.toNat * 4) r4 then .error "truncated thread array"
    else
      let (threads, r5) ← decodeMany decodeThread nThreads.toNat r4 #[]
      let (finalObs, tail) ← decode (α := Observable) r5
      if !tail.isEmpty then .error "trailing bytes in history"
      else .ok { config := cfg, outcome := .started initObs threads finalObs }
  | _ => .error "invalid history outcome tag"

theorem decodeHistory_encodeHistory {Config Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    (h : History Config Op Response Observable InitErr)
    (hbound : match h.outcome with
      | .rejected _ => True
      | .started _ threads _ =>
        threads.size < UInt32.size ∧ ∀ t ∈ threads.toList, t.size < UInt32.size) :
    decodeHistory (encodeHistory h) = .ok h := by
  cases h with
  | mk cfg outcome =>
    cases outcome with
    | rejected err =>
      unfold decodeHistory encodeHistory
      simp only [bind, Except.bind, WireCodec.roundtrip]
      have hrt := WireCodec.roundtrip err []
      simp only [List.append_nil] at hrt
      simp [hrt]
    | started initObs threads finalObs =>
      obtain ⟨hT, hOps⟩ := hbound
      unfold decodeHistory encodeHistory
      simp only [bind, Except.bind, WireCodec.roundtrip, List.cons_append, List.append_assoc]
      have hnat : (UInt32.ofNat threads.size).toNat = threads.size := by
        simp [Nat.mod_eq_of_lt hT]
      rw [hnat]
      have hlen : threads.size * 4 ≤ (threads.toList.flatMap encodeThread ++ encode finalObs).length := by
        rw [List.length_append]
        have h1 := flatMap_length_ge (encodeThread (Op := Op) (Response := Response)) 4
          encodeThread_length_ge threads.toList
        simp only [Array.length_toList] at h1
        omega
      have hhas : hasAtLeast (threads.size * 4) (threads.toList.flatMap encodeThread ++ encode finalObs) = true :=
        (hasAtLeast_iff_le_length _ _).mpr hlen
      simp only [hhas, Bool.not_true, Bool.false_eq_true, ↓reduceIte]
      have hdm : ∀ (ts : List (Array (RecordedOp Op Response))) (acc : Array (Array (RecordedOp Op Response)))
          (rest : List UInt8),
          (∀ t ∈ ts, t.size < UInt32.size) →
          decodeMany decodeThread ts.length (ts.flatMap encodeThread ++ rest) acc = .ok (acc ++ ts.toArray, rest) := by
        intro ts
        induction ts with
        | nil => intro acc rest _; simp [decodeMany]
        | cons t ts ih =>
          intro acc rest hts
          simp only [List.length_cons, List.flatMap_cons, List.append_assoc, decodeMany, bind, Except.bind]
          rw [decodeThread_encodeThread t _ (hts t List.mem_cons_self)]
          dsimp only
          rw [ih (acc.push t) rest (fun u hu => hts u (List.mem_cons_of_mem t hu))]
          congr 1
          apply Prod.ext
          · apply Array.ext'
            simp
          · rfl
      have hdm' := hdm threads.toList #[] (encode finalObs) hOps
      simp only [Array.length_toList, Array.empty_append, Array.toArray_toList] at hdm'
      rw [hdm']
      have hrt := WireCodec.roundtrip finalObs []
      simp only [List.append_nil] at hrt
      simp [hrt]

def encodeOpRef (r : OpRef) : List UInt8 :=
  encode (UInt32.ofNat r.tid) ++ encode (UInt32.ofNat r.seq)

def decodeOpRef (bs : List UInt8) : Except String (OpRef × List UInt8) := do
  let (tid, r1) ← decode (α := UInt32) bs
  let (seq, r2) ← decode (α := UInt32) r1
  return ({ tid := tid.toNat, seq := seq.toNat }, r2)

theorem encodeOpRef_length_ge (r : OpRef) : 8 ≤ (encodeOpRef r).length := by
  simp only [encodeOpRef, List.length_append]
  have h1 : (encode (UInt32.ofNat r.tid)).length = 4 := encodeLE_length 4 (UInt32.ofNat r.tid).toNat
  have h2 : (encode (UInt32.ofNat r.seq)).length = 4 := encodeLE_length 4 (UInt32.ofNat r.seq).toNat
  omega

theorem decodeOpRef_encodeOpRef (r : OpRef) (rest : List UInt8)
    (htid : r.tid < UInt32.size) (hseq : r.seq < UInt32.size) :
    decodeOpRef (encodeOpRef r ++ rest) = .ok (r, rest) := by
  unfold decodeOpRef encodeOpRef
  simp only [List.append_assoc, bind, Except.bind, pure, Except.pure, WireCodec.roundtrip]
  have h1 : (UInt32.ofNat r.tid).toNat = r.tid := by simp [Nat.mod_eq_of_lt htid]
  have h2 : (UInt32.ofNat r.seq).toNat = r.seq := by simp [Nat.mod_eq_of_lt hseq]
  rw [h1, h2]

def encodeOpRefs (refs : Array OpRef) : List UInt8 :=
  encode (UInt32.ofNat refs.size) ++ refs.toList.flatMap encodeOpRef

def decodeOpRefs (bs : List UInt8) : Except String (Array OpRef × List UInt8) := do
  let (cnt, r1) ← decode (α := UInt32) bs
  if !hasAtLeast (cnt.toNat * 8) r1 then .error "truncated op ref list"
  else decodeMany decodeOpRef cnt.toNat r1 #[]

theorem decodeOpRefs_encodeOpRefs (refs : Array OpRef) (rest : List UInt8)
    (hsize : refs.size < UInt32.size)
    (hrefs : ∀ r ∈ refs.toList, r.tid < UInt32.size ∧ r.seq < UInt32.size) :
    decodeOpRefs (encodeOpRefs refs ++ rest) = .ok (refs, rest) := by
  unfold decodeOpRefs encodeOpRefs
  rw [List.append_assoc]
  simp only [bind, Except.bind, WireCodec.roundtrip]
  have hnat : (UInt32.ofNat refs.size).toNat = refs.size := by simp [Nat.mod_eq_of_lt hsize]
  rw [hnat]
  have hlen : refs.size * 8 ≤ (refs.toList.flatMap encodeOpRef ++ rest).length := by
    rw [List.length_append]
    have h1 := flatMap_length_ge encodeOpRef 8 encodeOpRef_length_ge refs.toList
    simp only [Array.length_toList] at h1
    omega
  have hhas : hasAtLeast (refs.size * 8) (refs.toList.flatMap encodeOpRef ++ rest) = true :=
    (hasAtLeast_iff_le_length _ _).mpr hlen
  simp only [hhas, Bool.not_true, Bool.false_eq_true, ↓reduceIte]
  have hdm : ∀ (rs : List OpRef) (acc : Array OpRef) (tail : List UInt8),
      (∀ r ∈ rs, r.tid < UInt32.size ∧ r.seq < UInt32.size) →
      decodeMany decodeOpRef rs.length (rs.flatMap encodeOpRef ++ tail) acc = .ok (acc ++ rs.toArray, tail) := by
    intro rs
    induction rs with
    | nil => intro acc tail _; simp [decodeMany]
    | cons r rs ih =>
      intro acc tail hrs
      obtain ⟨ht, hs⟩ := hrs r List.mem_cons_self
      simp only [List.length_cons, List.flatMap_cons, List.append_assoc, decodeMany, bind, Except.bind]
      rw [decodeOpRef_encodeOpRef r _ ht hs]
      dsimp only
      rw [ih (acc.push r) tail (fun u hu => hrs u (List.mem_cons_of_mem r hu))]
      congr 1
      apply Prod.ext
      · apply Array.ext'
        simp
      · rfl
  have hdm' := hdm refs.toList #[] rest hrefs
  simp only [Array.length_toList, Array.empty_append, Array.toArray_toList] at hdm'
  exact hdm'

def encodeReadyFailure {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (rf : ReadyFailure Op Response) : List UInt8 :=
  encode (UInt32.ofNat rf.tid) ++ encode (UInt32.ofNat rf.seq) ++
    encode rf.op ++ encode rf.actual ++ encode rf.expected

def decodeReadyFailure {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (bs : List UInt8) : Except String (ReadyFailure Op Response × List UInt8) := do
  let (tid, r1) ← decode (α := UInt32) bs
  let (seq, r2) ← decode (α := UInt32) r1
  let (op, r3) ← decode (α := Op) r2
  let (actual, r4) ← decode (α := Response) r3
  let (expected, r5) ← decode (α := Option Response) r4
  return ({ tid := tid.toNat, seq := seq.toNat, op, actual, expected }, r5)

theorem encodeReadyFailure_length_ge {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (rf : ReadyFailure Op Response) : 8 ≤ (encodeReadyFailure rf).length := by
  simp only [encodeReadyFailure, List.length_append]
  have h1 : (encode (UInt32.ofNat rf.tid)).length = 4 := encodeLE_length 4 (UInt32.ofNat rf.tid).toNat
  have h2 : (encode (UInt32.ofNat rf.seq)).length = 4 := encodeLE_length 4 (UInt32.ofNat rf.seq).toNat
  omega

theorem decodeReadyFailure_encodeReadyFailure {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (rf : ReadyFailure Op Response) (rest : List UInt8)
    (htid : rf.tid < UInt32.size) (hseq : rf.seq < UInt32.size) :
    decodeReadyFailure (encodeReadyFailure rf ++ rest) = .ok (rf, rest) := by
  unfold decodeReadyFailure encodeReadyFailure
  simp only [List.append_assoc, bind, Except.bind, pure, Except.pure, WireCodec.roundtrip]
  have h1 : (UInt32.ofNat rf.tid).toNat = rf.tid := by simp [Nat.mod_eq_of_lt htid]
  have h2 : (UInt32.ofNat rf.seq).toNat = rf.seq := by simp [Nat.mod_eq_of_lt hseq]
  rw [h1, h2]

def encodeReadyFailures {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (rfs : Array (ReadyFailure Op Response)) : List UInt8 :=
  encode (UInt32.ofNat rfs.size) ++ rfs.toList.flatMap encodeReadyFailure

def decodeReadyFailures {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (bs : List UInt8) : Except String (Array (ReadyFailure Op Response) × List UInt8) := do
  let (cnt, r1) ← decode (α := UInt32) bs
  if !hasAtLeast (cnt.toNat * 8) r1 then .error "truncated ready failures"
  else decodeMany decodeReadyFailure cnt.toNat r1 #[]

theorem decodeReadyFailures_encodeReadyFailures {Op Response : Type} [WireCodec Op] [WireCodec Response]
    (rfs : Array (ReadyFailure Op Response)) (rest : List UInt8)
    (hsize : rfs.size < UInt32.size)
    (hrfs : ∀ rf ∈ rfs.toList, rf.tid < UInt32.size ∧ rf.seq < UInt32.size) :
    decodeReadyFailures (encodeReadyFailures rfs ++ rest) = .ok (rfs, rest) := by
  unfold decodeReadyFailures encodeReadyFailures
  rw [List.append_assoc]
  simp only [bind, Except.bind, WireCodec.roundtrip]
  have hnat : (UInt32.ofNat rfs.size).toNat = rfs.size := by simp [Nat.mod_eq_of_lt hsize]
  rw [hnat]
  have hlen : rfs.size * 8 ≤ (rfs.toList.flatMap encodeReadyFailure ++ rest).length := by
    rw [List.length_append]
    have h1 := flatMap_length_ge (encodeReadyFailure (Op := Op) (Response := Response)) 8
      encodeReadyFailure_length_ge rfs.toList
    simp only [Array.length_toList] at h1
    omega
  have hhas : hasAtLeast (rfs.size * 8) (rfs.toList.flatMap encodeReadyFailure ++ rest) = true :=
    (hasAtLeast_iff_le_length _ _).mpr hlen
  simp only [hhas, Bool.not_true, Bool.false_eq_true, ↓reduceIte]
  have hdm : ∀ (xs : List (ReadyFailure Op Response)) (acc : Array (ReadyFailure Op Response))
      (tail : List UInt8),
      (∀ rf ∈ xs, rf.tid < UInt32.size ∧ rf.seq < UInt32.size) →
      decodeMany decodeReadyFailure xs.length (xs.flatMap encodeReadyFailure ++ tail) acc =
        .ok (acc ++ xs.toArray, tail) := by
    intro xs
    induction xs with
    | nil => intro acc tail _; simp [decodeMany]
    | cons rf xs ih =>
      intro acc tail hxs
      obtain ⟨ht, hs⟩ := hxs rf List.mem_cons_self
      simp only [List.length_cons, List.flatMap_cons, List.append_assoc, decodeMany, bind, Except.bind]
      rw [decodeReadyFailure_encodeReadyFailure rf _ ht hs]
      dsimp only
      rw [ih (acc.push rf) tail (fun u hu => hxs u (List.mem_cons_of_mem rf hu))]
      congr 1
      apply Prod.ext
      · apply Array.ext'
        simp
      · rfl
  have hdm' := hdm rfs.toList #[] rest hrfs
  simp only [Array.length_toList, Array.empty_append, Array.toArray_toList] at hdm'
  exact hdm'

def encodeFailureDetail {Op Response Observable InitErr : Type}
    [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr] :
    FailureDetail Op Response Observable InitErr → List UInt8
  | .initRejectedMismatch specErr implErr => 0 :: encode specErr ++ encode implErr
  | .initExpectedReject specErr implObs => 1 :: encode specErr ++ encode implObs
  | .initUnexpectedReject specObs implErr => 2 :: encode specObs ++ encode implErr
  | .initObsMismatch specObs implObs => 3 :: encode specObs ++ encode implObs
  | .stuckAtFrontier prefixOps obsAtPrefix ready =>
    4 :: encodeOpRefs prefixOps ++ encode obsAtPrefix ++ encodeReadyFailures ready
  | .quiescentObserveMismatch witness expectedObs actualObs =>
    5 :: encodeOpRefs witness ++ encode expectedObs ++ encode actualObs

def decodeFailureDetail {Op Response Observable InitErr : Type}
    [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr] :
    List UInt8 → Except String (FailureDetail Op Response Observable InitErr × List UInt8)
  | 0 :: bs => do
    let (specErr, r1) ← decode (α := InitErr) bs
    let (implErr, r2) ← decode (α := InitErr) r1
    return (.initRejectedMismatch specErr implErr, r2)
  | 1 :: bs => do
    let (specErr, r1) ← decode (α := InitErr) bs
    let (implObs, r2) ← decode (α := Observable) r1
    return (.initExpectedReject specErr implObs, r2)
  | 2 :: bs => do
    let (specObs, r1) ← decode (α := Observable) bs
    let (implErr, r2) ← decode (α := InitErr) r1
    return (.initUnexpectedReject specObs implErr, r2)
  | 3 :: bs => do
    let (specObs, r1) ← decode (α := Observable) bs
    let (implObs, r2) ← decode (α := Observable) r1
    return (.initObsMismatch specObs implObs, r2)
  | 4 :: bs => do
    let (prefixOps, r1) ← decodeOpRefs bs
    let (obsAtPrefix, r2) ← decode (α := Observable) r1
    let (ready, r3) ← decodeReadyFailures (Op := Op) (Response := Response) r2
    return (.stuckAtFrontier prefixOps obsAtPrefix ready, r3)
  | 5 :: bs => do
    let (witness, r1) ← decodeOpRefs bs
    let (expectedObs, r2) ← decode (α := Observable) r1
    let (actualObs, r3) ← decode (α := Observable) r2
    return (.quiescentObserveMismatch witness expectedObs actualObs, r3)
  | _ => .error "invalid failure detail tag"

def encodeUnknownDetail {Observable : Type} [WireCodec Observable]
    (d : UnknownDetail Observable) : List UInt8 :=
  encode (UInt64.ofNat d.maxSteps) ++
    encode (UInt64.ofNat d.stepsExecuted) ++
    encode (UInt64.ofNat d.statesVisited) ++
    encode (UInt64.ofNat d.totalOps) ++
    encode d.hasStateEq ++
    encode d.hasStateHash ++
    encodeOpRefs d.bestPrefix ++
    encode d.obsAtPrefix

def decodeUnknownDetail {Observable : Type} [WireCodec Observable]
    (bs : List UInt8) : Except String (UnknownDetail Observable × List UInt8) := do
  let (maxSteps, r1) ← decode (α := UInt64) bs
  let (stepsExecuted, r2) ← decode (α := UInt64) r1
  let (statesVisited, r3) ← decode (α := UInt64) r2
  let (totalOps, r4) ← decode (α := UInt64) r3
  let (hasStateEq, r5) ← decode (α := Bool) r4
  let (hasStateHash, r6) ← decode (α := Bool) r5
  let (bestPrefix, r7) ← decodeOpRefs r6
  let (obsAtPrefix, r8) ← decode (α := Observable) r7
  return ({
    maxSteps := maxSteps.toNat
    stepsExecuted := stepsExecuted.toNat
    statesVisited := statesVisited.toNat
    totalOps := totalOps.toNat
    hasStateEq
    hasStateHash
    bestPrefix
    obsAtPrefix
  }, r8)

def encodeVerdict {Op Response Observable InitErr : Type}
    [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr] :
    Verdict Op Response Observable InitErr → List UInt8
  | .linearizable witness => 0 :: encodeOpRefs witness
  | .nonLinearizable detail => 1 :: encodeFailureDetail detail
  | .unknown detail => 2 :: encodeUnknownDetail detail
  | .malformedHistory reason => 3 :: encode reason

def decodeVerdict {Op Response Observable InitErr : Type}
    [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr] :
    List UInt8 → Except String (Verdict Op Response Observable InitErr)
  | 0 :: bs => do
    let (witness, tail) ← decodeOpRefs bs
    if !tail.isEmpty then .error "trailing bytes in linearizable verdict"
    else .ok (.linearizable witness)
  | 1 :: bs => do
    let (detail, tail) ← decodeFailureDetail (Op := Op) (Response := Response)
      (Observable := Observable) (InitErr := InitErr) bs
    if !tail.isEmpty then .error "trailing bytes in failure verdict"
    else .ok (.nonLinearizable detail)
  | 2 :: bs => do
    let (detail, tail) ← decodeUnknownDetail (Observable := Observable) bs
    if !tail.isEmpty then .error "trailing bytes in unknown verdict"
    else .ok (.unknown detail)
  | 3 :: bs => do
    let (reason, tail) ← decode (α := String) bs
    if !tail.isEmpty then .error "trailing bytes in malformed verdict"
    else .ok (.malformedHistory reason)
  | _ => .error "invalid verdict encoding"

def opRefsBounded (refs : Array OpRef) : Prop :=
  refs.size < UInt32.size ∧ ∀ r ∈ refs.toList, r.tid < UInt32.size ∧ r.seq < UInt32.size

def unknownBounded {Observable : Type} (d : UnknownDetail Observable) : Prop :=
  d.maxSteps < UInt64.size ∧
    d.stepsExecuted < UInt64.size ∧
    d.statesVisited < UInt64.size ∧
    d.totalOps < UInt64.size ∧
    opRefsBounded d.bestPrefix

def verdictBounded {Op Response Observable InitErr : Type} :
    Verdict Op Response Observable InitErr → Prop
  | .linearizable w => opRefsBounded w
  | .nonLinearizable (.stuckAtFrontier pref _ ready) =>
    opRefsBounded pref ∧ ready.size < UInt32.size ∧
      ∀ rf ∈ ready.toList, rf.tid < UInt32.size ∧ rf.seq < UInt32.size
  | .nonLinearizable (.quiescentObserveMismatch w _ _) => opRefsBounded w
  | .unknown detail => unknownBounded detail
  | _ => True

theorem decodeUnknownDetail_encodeUnknownDetail {Observable : Type} [WireCodec Observable]
    (d : UnknownDetail Observable) (rest : List UInt8) (hbound : unknownBounded d) :
    decodeUnknownDetail (encodeUnknownDetail d ++ rest) = .ok (d, rest) := by
  obtain ⟨hmax, hsteps, hvis, htot, ⟨hps, hpr⟩⟩ := hbound
  unfold decodeUnknownDetail encodeUnknownDetail
  simp only [List.append_assoc, bind, Except.bind, pure, Except.pure, WireCodec.roundtrip]
  rw [decodeOpRefs_encodeOpRefs d.bestPrefix _ hps hpr]
  dsimp only
  simp only [WireCodec.roundtrip]
  have h1 : (UInt64.ofNat d.maxSteps).toNat = d.maxSteps := by simp [Nat.mod_eq_of_lt hmax]
  have h2 : (UInt64.ofNat d.stepsExecuted).toNat = d.stepsExecuted := by simp [Nat.mod_eq_of_lt hsteps]
  have h3 : (UInt64.ofNat d.statesVisited).toNat = d.statesVisited := by simp [Nat.mod_eq_of_lt hvis]
  have h4 : (UInt64.ofNat d.totalOps).toNat = d.totalOps := by simp [Nat.mod_eq_of_lt htot]
  rw [h1, h2, h3, h4]

theorem decodeVerdict_encodeVerdict {Op Response Observable InitErr : Type}
    [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    (v : Verdict Op Response Observable InitErr) (hbound : verdictBounded v) :
    decodeVerdict (encodeVerdict v) = .ok v := by
  cases v with
  | linearizable w =>
    obtain ⟨hs, hr⟩ := hbound
    unfold decodeVerdict encodeVerdict
    have h := decodeOpRefs_encodeOpRefs w [] hs hr
    simp only [List.append_nil] at h
    simp [bind, Except.bind, h]
  | unknown detail =>
    unfold decodeVerdict encodeVerdict
    have h := decodeUnknownDetail_encodeUnknownDetail detail [] hbound
    simp only [List.append_nil] at h
    simp [bind, Except.bind, h]
  | malformedHistory reason =>
    unfold decodeVerdict encodeVerdict
    have h := WireCodec.roundtrip reason []
    simp only [List.append_nil] at h
    simp [bind, Except.bind, h]
  | nonLinearizable detail =>
    cases detail with
    | initRejectedMismatch a b =>
      unfold decodeVerdict encodeVerdict decodeFailureDetail encodeFailureDetail
      have hb := WireCodec.roundtrip b []
      simp only [List.append_nil] at hb
      simp [bind, Except.bind, pure, Except.pure, WireCodec.roundtrip, hb]
    | initExpectedReject a b =>
      unfold decodeVerdict encodeVerdict decodeFailureDetail encodeFailureDetail
      have hb := WireCodec.roundtrip b []
      simp only [List.append_nil] at hb
      simp [bind, Except.bind, pure, Except.pure, WireCodec.roundtrip, hb]
    | initUnexpectedReject a b =>
      unfold decodeVerdict encodeVerdict decodeFailureDetail encodeFailureDetail
      have hb := WireCodec.roundtrip b []
      simp only [List.append_nil] at hb
      simp [bind, Except.bind, pure, Except.pure, WireCodec.roundtrip, hb]
    | initObsMismatch a b =>
      unfold decodeVerdict encodeVerdict decodeFailureDetail encodeFailureDetail
      have hb := WireCodec.roundtrip b []
      simp only [List.append_nil] at hb
      simp [bind, Except.bind, pure, Except.pure, WireCodec.roundtrip, hb]
    | stuckAtFrontier pref obs ready =>
      obtain ⟨⟨hps, hpr⟩, hrs, hrr⟩ := hbound
      unfold decodeVerdict encodeVerdict decodeFailureDetail encodeFailureDetail
      simp only [List.cons_append, List.append_assoc, bind, Except.bind, pure, Except.pure]
      rw [decodeOpRefs_encodeOpRefs pref _ hps hpr]
      dsimp only
      simp only [WireCodec.roundtrip]
      have hrf := decodeReadyFailures_encodeReadyFailures ready [] hrs hrr
      simp only [List.append_nil] at hrf
      simp [hrf]
    | quiescentObserveMismatch w exp act =>
      obtain ⟨hws, hwr⟩ := hbound
      unfold decodeVerdict encodeVerdict decodeFailureDetail encodeFailureDetail
      simp only [List.cons_append, List.append_assoc, bind, Except.bind, pure, Except.pure]
      rw [decodeOpRefs_encodeOpRefs w _ hws hwr]
      dsimp only
      have ha := WireCodec.roundtrip act []
      simp only [List.append_nil] at ha
      simp [WireCodec.roundtrip, ha]

def checkHistoryBytes {Config State Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [StateEq? State] [StateHash? State]
    (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (raw : ByteArray) (maxSteps : UInt64) : Option ByteArray :=
  match decodeHistory (Config := Config) (Op := Op) (Response := Response)
      (Observable := Observable) (InitErr := InitErr) raw.data.toList with
  | .error _ => none
  | .ok hist =>
    let v := checkHistory spec hist maxSteps.toNat
    some ⟨(encodeVerdict v).toArray⟩

def checkHistoryRelationalBytes {Config State Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [StateEq? State] [StateHash? State]
    (spec : RelationalSpec Config State Op Response Observable InitErr)
    (raw : ByteArray) (maxSteps : UInt64) : Option ByteArray :=
  match decodeHistory (Config := Config) (Op := Op) (Response := Response)
      (Observable := Observable) (InitErr := InitErr) raw.data.toList with
  | .error _ => none
  | .ok hist =>
    let v := checkHistoryRelational spec hist maxSteps.toNat
    some ⟨(encodeVerdict v).toArray⟩

end Styx.Linearize
