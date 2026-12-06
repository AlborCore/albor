#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "albor/automation/deferred_reply.h"

using namespace albor::automation;

TEST(DeferredReplyChecks, AReplyIsNotReadyUntilItIsCompleted) {
    // arrange a reply no worker has finished, which is the state a first poll sees (§6.1, §10.3)
    DeferredReply reply;
    // assert a poll before the worker completes has nothing to take, which is stated rather than guessed (§10.3)
    EXPECT_FALSE(reply.ready());
    const AutomationResult early = reply.take();
    EXPECT_FALSE(early.ok);
    EXPECT_EQ(early.error, "the reply is not ready");
    // act the worker completes the answer, which is the moment the reply becomes deliverable (§10.3)
    reply.complete(AutomationResult::answered(ValueKind::Image, std::string("\x89PNG", 4)));
    // assert the reply is ready and carries the worker's own answer (§6.1, §10.3)
    EXPECT_TRUE(reply.ready());
    const AutomationResult taken = reply.take();
    EXPECT_TRUE(taken.ok);
    EXPECT_EQ(taken.kind, ValueKind::Image);
    EXPECT_EQ(taken.payload, std::string("\x89PNG", 4));
    // assert the reply is consumed once, because the connection delivers it once (§10.3)
    EXPECT_FALSE(reply.ready());
}

TEST(DeferredReplyChecks, OnlyTheFirstCompletionWins) {
    // arrange a reply a worker completes twice, which no transport may deliver twice (§10.3)
    DeferredReply reply;
    reply.complete(AutomationResult::answered("first"));
    reply.complete(AutomationResult::answered("second"));
    // act and assert the first answer is the one a client receives (§10.3)
    const AutomationResult taken = reply.take();
    EXPECT_TRUE(taken.ok);
    EXPECT_EQ(taken.payload, "first");
}

TEST(DeferredReplyChecks, ACompletionCannotDeferAgain) {
    // arrange a completion that names another worker, which no later poll could ever reach (§10.3)
    DeferredReply reply;
    reply.complete(AutomationResult::deferred(std::make_shared<DeferredReply>()));
    // act the completed reply is taken, which must not carry a second pending cell (§6.1, §10.3)
    ASSERT_TRUE(reply.ready());
    const AutomationResult taken = reply.take();
    // assert the result is complete, because a nested pending reply would never land (§10.3)
    EXPECT_FALSE(taken.waiting());
}
