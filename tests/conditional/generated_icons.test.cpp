#include <memory>
#include <string_view>

#include <gtest/gtest.h>

#include "albor/render/icon_set.h"
#include "albor_embedded_icons.h"

using namespace albor;

TEST(GeneratedIconChecks, EmbedsTheDeclaredIdentityAndSizes) {
    // act the generated unit is asked for the set the build embedded (§5.1)
    const std::shared_ptr<const IconSet> icons = generated::application_icon();
    // assert the identity and the sizes are the ones the build declared (§5.1, §5.3)
    EXPECT_EQ(generated::APPLICATION_ID, std::string_view("org.albor.tests.icons"));
    ASSERT_NE(icons, nullptr);
    ASSERT_EQ(icons->sizes().size(), 2u);
    EXPECT_EQ(icons->sizes()[0]->width(), 16u);
    EXPECT_EQ(icons->sizes()[1]->width(), 32u);
    EXPECT_EQ(icons->largest()->width(), 32u);
}

TEST(GeneratedIconChecks, TheAccessorDecodesTheSetOnce) {
    // act the accessor is asked twice, which every window of a run does (§5.1)
    const std::shared_ptr<const IconSet> first = generated::application_icon();
    const std::shared_ptr<const IconSet> second = generated::application_icon();
    // assert the second call hands back the same decoded set (§5.1)
    EXPECT_EQ(first.get(), second.get());
}
