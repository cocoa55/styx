#pragma once

#include "no_eq_queue_contract.hpp"
#include "queue_impl.hpp"

namespace styx_test {

struct NoEqQueueTypes {
  using Config = styx::no_eq_queue::spec::Config;
  using Op = styx::no_eq_queue::spec::Op;
  using Response = styx::no_eq_queue::spec::Response;
  using Observable = styx::no_eq_queue::spec::Observable;
  using InitError = styx::no_eq_queue::spec::InitError;
  using OpTryPush = styx::no_eq_queue::OpTryPush;
  using OpTryPop = styx::no_eq_queue::OpTryPop;
  using ReplyAccepted = styx::no_eq_queue::ReplyAccepted;
  using ReplyItem = styx::no_eq_queue::ReplyItem;
};

using NoEqQueue = ConcurrentQueue<NoEqQueueTypes>;

static_assert(styx::no_eq_queue::Implementation<NoEqQueue>);

}
