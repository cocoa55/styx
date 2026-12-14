import Styx

namespace StyxTest.Explain

open Styx.Explain

#guard prettyBytes "{ method := [71, 69, 84], url := [47, 97, 47, 98] }" == "{ method := \"GET\", url := \"/a/b\" }"
#guard prettyBytes "v := [104, 0, 9, 200, 13, 10]" == "v := \"h\\x00\\t\\xc8\\r\\n\""
#guard prettyBytes "xs := [100], ys := [1, 2, 3], e := [], big := [300, 65, 66]" ==
  "xs := [100], ys := [1, 2, 3], e := [], big := [300, 65, 66]"
#guard prettyBytes "[[65, 66, 67], [1, 2, 3]]" == "[\"ABC\", [1, 2, 3]]"

end StyxTest.Explain
