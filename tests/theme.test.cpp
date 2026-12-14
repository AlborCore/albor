// tests for the theme: a theme is a value holder, so every entry point is a write that a reader confirms

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "albor/style/theme.h"
#include "albor/style/theme_builder.h"
#include "albor/widgets/slider.h"
#include "albor/widgets/theme_controller.h"
#include "albor/widgets/widget.h"

namespace albor
{
    namespace
    {

        // the five control states a palette keeps one entry per, in the order the resolver indexes (§6.1)
        constexpr ControlState kStates[] = {ControlState::Normal, ControlState::Hovered, ControlState::Pressed, ControlState::Disabled, ControlState::Focused};

        // how many states the resolver can return, which is what the tables are sized by (§6.1)
        constexpr std::size_t kStateCount = sizeof(kStates) / sizeof(kStates[0]);

    } // namespace

    TEST(Theme, AStatefulEntryLandsInItsOwnSlot) {
        // arrange
        Theme theme;
        const Color red{1.0f, 0.0f, 0.0f, 1.0f};
        const Color green{0.0f, 1.0f, 0.0f, 1.0f};
        const Color blue{0.0f, 0.0f, 1.0f, 1.0f};
        const Color white{1.0f, 1.0f, 1.0f, 1.0f};
        // act each state is written on its own
        theme.set_button_plate(ControlState::Hovered, red);
        theme.set_button_plate(ControlState::Pressed, green);
        theme.set_button_plate(ControlState::Disabled, blue);
        theme.set_button_plate(white);
        // assert the state selects the entry, so no two controls share a colour (§6.1)
        EXPECT_EQ(theme.palette().button_plate[1], red);
        EXPECT_EQ(theme.palette().button_plate[2], green);
        EXPECT_EQ(theme.palette().button_plate[3], blue);
        // assert the plain entry point names the normal state, because that is the common case (§6.1)
        EXPECT_EQ(theme.palette().button_plate[0], white);
    }

    TEST(Theme, TheCommonCaseEntryPointsNameTheNormalState) {
        // arrange
        Theme theme;
        const Color red{1.0f, 0.0f, 0.0f, 1.0f};
        const Color green{0.0f, 1.0f, 0.0f, 1.0f};
        const Color blue{0.0f, 0.0f, 1.0f, 1.0f};
        // act every control's plain entry point is called
        theme.set_button_label(red);
        theme.set_checkbox_fill(green);
        theme.set_checkbox_outline(blue);
        theme.set_slider_track(red);
        theme.set_slider_thumb(green);
        theme.set_label_foreground(blue);
        // assert each one wrote the normal entry, because the resolver reads index zero for the common case (§6.1)
        EXPECT_EQ(theme.palette().button_label[0], red);
        EXPECT_EQ(theme.palette().checkbox_fill[0], green);
        EXPECT_EQ(theme.palette().checkbox_outline[0], blue);
        EXPECT_EQ(theme.palette().slider_track[0], red);
        EXPECT_EQ(theme.palette().slider_thumb[0], green);
        EXPECT_EQ(theme.palette().label_foreground[0], blue);
    }

    TEST(Theme, EveryControlKeepsOneEntryPerState) {
        // arrange
        Theme theme;
        const Color red{1.0f, 0.0f, 0.0f, 1.0f};
        const Color green{0.0f, 1.0f, 0.0f, 1.0f};
        const Color blue{0.0f, 0.0f, 1.0f, 1.0f};
        const Color white{1.0f, 1.0f, 1.0f, 1.0f};
        // act every state is written for every stateful control
        for (const ControlState state : kStates) {
            theme.set_button_plate(state, red);
            theme.set_button_label(state, green);
            theme.set_checkbox_fill(state, blue);
            theme.set_checkbox_outline(state, white);
            theme.set_slider_track(state, red);
            theme.set_slider_thumb(state, green);
            theme.set_label_foreground(state, blue);
            theme.set_scrollbar_track(state, white);
            theme.set_scrollbar_thumb(state, red);
            theme.set_text_field_text(state, red);
            theme.set_text_field_placeholder(state, green);
            theme.set_text_field_line_number(state, blue);
            theme.set_text_field_caret(state, blue);
            theme.set_text_field_selection(state, white);
            theme.set_focus_ring(state, red);
            theme.set_canvas_background(state, green);
        }
        // assert every state of every control took the write, so a hover and a press differ (§6.1)
        for (std::size_t index = 0; index < kStateCount; ++index) {
            EXPECT_EQ(theme.palette().button_plate[index], red);
            EXPECT_EQ(theme.palette().button_label[index], green);
            EXPECT_EQ(theme.palette().checkbox_fill[index], blue);
            EXPECT_EQ(theme.palette().checkbox_outline[index], white);
            EXPECT_EQ(theme.palette().slider_track[index], red);
            EXPECT_EQ(theme.palette().slider_thumb[index], green);
            EXPECT_EQ(theme.palette().label_foreground[index], blue);
            EXPECT_EQ(theme.palette().scrollbar_track[index], white);
            EXPECT_EQ(theme.palette().scrollbar_thumb[index], red);
            EXPECT_EQ(theme.palette().text_field_text[index], red);
            EXPECT_EQ(theme.palette().text_field_placeholder[index], green);
            EXPECT_EQ(theme.palette().text_field_line_number[index], blue);
            EXPECT_EQ(theme.palette().text_field_caret[index], blue);
            EXPECT_EQ(theme.palette().text_field_selection[index], white);
            EXPECT_EQ(theme.palette().focus_ring[index], red);
            EXPECT_EQ(theme.palette().canvas_background[index], green);
        }
        // the shorthand writes only the normal state, which is the common role edit (§6.1)
        theme.set_text_field_line_number(white);
        EXPECT_EQ(theme.palette().text_field_line_number[state_index(ControlState::Normal)], white);
    }

    TEST(Theme, TheSurfaceRoundTrips) {
        // arrange
        Theme theme;
        const Color ink{0.1f, 0.1f, 0.12f, 1.0f};
        // act
        theme.set_surface(ink);
        // assert the reader hands back the write, because the surface is what everything else sits on (§6.1)
        EXPECT_EQ(theme.surface(), ink);
    }

    TEST(Theme, TheMetricsRoundTrip) {
        // arrange
        Theme theme;
        // act every metric is written with the value its control is measured by (§8.2)
        theme.set_button_minimum(Size{40.0f, 22.0f});
        theme.set_checkbox_box(Size{20.0f, 20.0f});
        theme.set_checkbox_outline(1.5f);
        theme.set_slider_extent(Size{200.0f, 18.0f});
        theme.set_slider_track_thickness(6.0f);
        theme.set_slider_thumb(16.0f);
        theme.set_slider_step(0.25f);
        theme.set_corner_radius(4.0f);
        theme.set_scrollbar_extent(12.0f);
        theme.set_scrollbar_thumb_minimum(28.0f);
        theme.set_scroll_line_extent(30.0f);
        theme.set_radio_button_size(Size{18.0f, 18.0f});
        theme.set_radio_button_outline(1.5f);
        theme.set_radio_button_gap(7.0f);
        theme.set_radio_group_spacing(9.0f);
        theme.set_numeric_stepper_extent(Size{150.0f, 34.0f});
        theme.set_numeric_stepper_button_width(30.0f);
        theme.set_numeric_stepper_padding(7.0f);
        // assert every measurement follows the theme, which is what makes one theme reskin the app (§8.2)
        EXPECT_EQ(theme.metrics().button_minimum, (Size{40.0f, 22.0f}));
        EXPECT_EQ(theme.metrics().checkbox_box, (Size{20.0f, 20.0f}));
        EXPECT_FLOAT_EQ(theme.metrics().checkbox_outline, 1.5f);
        EXPECT_EQ(theme.metrics().slider_extent, (Size{200.0f, 18.0f}));
        EXPECT_FLOAT_EQ(theme.metrics().slider_track_thickness, 6.0f);
        EXPECT_FLOAT_EQ(theme.metrics().slider_thumb, 16.0f);
        EXPECT_FLOAT_EQ(theme.metrics().slider_step, 0.25f);
        EXPECT_FLOAT_EQ(theme.metrics().corner_radius, 4.0f);
        EXPECT_FLOAT_EQ(theme.metrics().scrollbar_extent, 12.0f);
        EXPECT_FLOAT_EQ(theme.metrics().scrollbar_thumb_minimum, 28.0f);
        EXPECT_FLOAT_EQ(theme.metrics().scroll_line_extent, 30.0f);
        EXPECT_EQ(theme.metrics().radio_button_size, (Size{18.0f, 18.0f}));
        EXPECT_FLOAT_EQ(theme.metrics().radio_button_outline, 1.5f);
        EXPECT_FLOAT_EQ(theme.metrics().radio_button_gap, 7.0f);
        EXPECT_FLOAT_EQ(theme.metrics().radio_group_spacing, 9.0f);
        EXPECT_EQ(theme.metrics().numeric_stepper_extent, (Size{150.0f, 34.0f}));
        EXPECT_FLOAT_EQ(theme.metrics().numeric_stepper_button_width, 30.0f);
        EXPECT_FLOAT_EQ(theme.metrics().numeric_stepper_padding, 7.0f);
    }

    TEST(Theme, TheMenuMetricsRoundTrip) {
        // arrange a theme whose menu metrics are written one by one (§8.2)
        Theme theme;
        // act every menu token takes the value the control is measured by (§8.2)
        theme.set_menu_padding(6.0f);
        theme.set_menu_gap(3.0f);
        theme.set_menu_item_height(26.0f);
        theme.set_menu_item_padding(14.0f);
        theme.set_menu_separator_inset(9.0f);
        theme.set_menu_separator_width(2.0f);
        theme.set_menu_maximum_height(360.0f);
        // assert every token reads back, which is what makes one theme resize every menu (§8.2)
        EXPECT_FLOAT_EQ(theme.metrics().menu_padding, 6.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_gap, 3.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_item_height, 26.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_item_padding, 14.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_separator_inset, 9.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_separator_width, 2.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_maximum_height, 360.0f);
    }

    TEST(Theme, APresetNamesItsMenuMetrics) {
        // arrange the three presets, each of which sizes a menu for its platform (§8.4)
        const Theme macos = Theme::macos(Accents{}, ColorScheme::Light);
        const Theme fluent = Theme::fluent(Accents{}, ColorScheme::Light);
        const Theme pro_dark = Theme::pro_dark(Accents{});
        // assert every preset carries a complete menu metric set rather than the shared fallback (§8.4)
        EXPECT_FLOAT_EQ(macos.metrics().menu_separator_inset, 8.0f);
        EXPECT_FLOAT_EQ(macos.metrics().menu_maximum_height, 600.0f);
        EXPECT_FLOAT_EQ(fluent.metrics().menu_gap, 0.0f);
        EXPECT_FLOAT_EQ(fluent.metrics().menu_item_height, 32.0f);
        EXPECT_FLOAT_EQ(fluent.metrics().menu_separator_inset, 12.0f);
        EXPECT_FLOAT_EQ(fluent.metrics().menu_maximum_height, 640.0f);
        EXPECT_FLOAT_EQ(pro_dark.metrics().menu_item_height, 24.0f);
        EXPECT_FLOAT_EQ(pro_dark.metrics().menu_item_padding, 10.0f);
        EXPECT_FLOAT_EQ(pro_dark.metrics().menu_separator_inset, 10.0f);
        EXPECT_FLOAT_EQ(pro_dark.metrics().menu_maximum_height, 480.0f);
    }

    TEST(Theme, ADefaultThemeIsUsableWithoutBeingTouched) {
        // arrange
        Theme theme;
        // act, assert the shipped defaults already describe a usable control, so an app needs no theme at all (§6.1)
        EXPECT_EQ(theme.palette().button_plate[0], (Color{0.20f, 0.55f, 0.90f, 1.0f}));
        EXPECT_EQ(theme.metrics().button_minimum, (Size{24.0f, 16.0f}));
        EXPECT_FLOAT_EQ(theme.metrics().scrollbar_thumb_minimum, 24.0f);
        EXPECT_FLOAT_EQ(theme.metrics().scroll_line_extent, 40.0f);
    }

    TEST(Theme, AWidgetReadsItsMetricsFromTheThemeItWasGiven) {
        // arrange
        BindingEngine engine;
        Slider slider(&engine);
        Theme theme;
        theme.set_slider_extent(Size{300.0f, 24.0f});
        theme.set_button_minimum(Size{60.0f, 30.0f});
        // act
        apply_theme(slider, theme);
        // assert the control measures to the theme, which is the whole point of a theme (§8.2)
        Size measured{};
        slider.measure(SizeConstraints::unconstrained(), measured);
        EXPECT_FLOAT_EQ(measured.width, 300.0f);
        EXPECT_EQ(slider.theme(), &theme);
    }

    TEST(Theme, TheFocusRingRoundTripsEveryState) {
        // arrange a ring colour per state, because a focus ring reads by state like any other role (§6.1)
        Theme theme;
        const Color red{1.0f, 0.0f, 0.0f, 1.0f};
        const Color green{0.0f, 1.0f, 0.0f, 1.0f};
        const Color blue{0.0f, 0.0f, 1.0f, 1.0f};
        const Color white{1.0f, 1.0f, 1.0f, 1.0f};
        // act every state is written on its own
        theme.set_focus_ring(ControlState::Normal, red);
        theme.set_focus_ring(ControlState::Hovered, green);
        theme.set_focus_ring(ControlState::Pressed, blue);
        theme.set_focus_ring(ControlState::Disabled, white);
        theme.set_focus_ring(ControlState::Focused, blue);
        // assert each state took its own colour, so a hover and a press differ (§6.1)
        EXPECT_EQ(theme.palette().focus_ring[state_index(ControlState::Normal)], red);
        EXPECT_EQ(theme.palette().focus_ring[state_index(ControlState::Hovered)], green);
        EXPECT_EQ(theme.palette().focus_ring[state_index(ControlState::Pressed)], blue);
        EXPECT_EQ(theme.palette().focus_ring[state_index(ControlState::Disabled)], white);
        EXPECT_EQ(theme.palette().focus_ring[state_index(ControlState::Focused)], blue);
    }

    TEST(Theme, TheFocusRingShorthandWritesTheFocusedEntry) {
        // arrange
        Theme theme;
        const Color red{1.0f, 0.0f, 0.0f, 1.0f};
        // act
        theme.set_focus_ring(red);
        // assert the shorthand wrote the focused entry, because the ring draws on the focus alone (§6.1)
        EXPECT_EQ(theme.palette().focus_ring[state_index(ControlState::Focused)], red);
        // assert the normal entry is untouched, because the ring is never drawn there (§6.1)
        EXPECT_NE(theme.palette().focus_ring[state_index(ControlState::Normal)], red);
    }

    TEST(Theme, TheCanvasBackgroundRoundTripsEveryState) {
        // arrange a plate colour per state, because a state visual reads by state (§6.1)
        Theme theme;
        const Color red{1.0f, 0.0f, 0.0f, 1.0f};
        const Color green{0.0f, 1.0f, 0.0f, 1.0f};
        const Color blue{0.0f, 0.0f, 1.0f, 1.0f};
        const Color white{1.0f, 1.0f, 1.0f, 1.0f};
        // act
        theme.set_canvas_background(ControlState::Normal, red);
        theme.set_canvas_background(ControlState::Hovered, green);
        theme.set_canvas_background(ControlState::Pressed, blue);
        theme.set_canvas_background(ControlState::Disabled, white);
        theme.set_canvas_background(ControlState::Focused, green);
        // assert each state took its own colour, so a hover and a press differ (§6.1)
        EXPECT_EQ(theme.palette().canvas_background[state_index(ControlState::Normal)], red);
        EXPECT_EQ(theme.palette().canvas_background[state_index(ControlState::Hovered)], green);
        EXPECT_EQ(theme.palette().canvas_background[state_index(ControlState::Pressed)], blue);
        EXPECT_EQ(theme.palette().canvas_background[state_index(ControlState::Disabled)], white);
        EXPECT_EQ(theme.palette().canvas_background[state_index(ControlState::Focused)], green);
    }

    TEST(Theme, TheCanvasBackgroundNormalEntryHasItsOwnShorthand) {
        // arrange
        Theme theme;
        const Color red{1.0f, 0.0f, 0.0f, 1.0f};
        // act
        theme.set_canvas_background(red);
        // assert
        EXPECT_EQ(theme.palette().canvas_background[state_index(ControlState::Normal)], red);
    }

    TEST(Theme, TheFocusRingMetricsRoundTrip) {
        // arrange
        Theme theme;
        // act every ring measurement is written with the value it is drawn from (§6.1, §6.2)
        theme.set_focus_ring_width(3.0f);
        theme.set_focus_ring_offset(4.0f);
        theme.set_focus_ring_radius(5.0f);
        // assert
        EXPECT_FLOAT_EQ(theme.metrics().focus_ring_width, 3.0f);
        EXPECT_FLOAT_EQ(theme.metrics().focus_ring_offset, 4.0f);
        EXPECT_FLOAT_EQ(theme.metrics().focus_ring_radius, 5.0f);
    }

    TEST(Theme, ADerivedThemeGivesEveryStateItsOwnEntry) {
        // arrange the two derived themes, because a builder is what an application actually installs (§6.1)
        const Theme dark = ThemeBuilder::dark(Accents{});
        const Theme light = ThemeBuilder::light(Accents{});
        // act, assert the focused plate and ring differ from the normal one in both schemes (§6.1)
        EXPECT_NE(dark.palette().button_plate[state_index(ControlState::Focused)], dark.palette().button_plate[state_index(ControlState::Normal)]);
        EXPECT_NE(light.palette().button_plate[state_index(ControlState::Focused)], light.palette().button_plate[state_index(ControlState::Normal)]);
        EXPECT_NE(dark.palette().focus_ring[state_index(ControlState::Focused)], dark.palette().focus_ring[state_index(ControlState::Normal)]);
        EXPECT_NE(light.palette().focus_ring[state_index(ControlState::Focused)], light.palette().focus_ring[state_index(ControlState::Normal)]);
        // assert the resting ring is invisible in both schemes, because nothing is focused at rest (§6.1)
        EXPECT_FLOAT_EQ(dark.palette().focus_ring[state_index(ControlState::Normal)].alpha, 0.0f);
        EXPECT_FLOAT_EQ(light.palette().focus_ring[state_index(ControlState::Normal)].alpha, 0.0f);
    }

} // namespace albor

namespace albor
{
    TEST(ThemePresets, TheMacosPresetSizesAControlToTheGuide) {
        // arrange the default accent set, which is what an application that customises nothing takes (§8.4)
        const Theme macos = Theme::macos(Accents{}, ColorScheme::Dark);
        // assert the control metrics are the ones the interface guide names (§8.4)
        EXPECT_EQ(macos.metrics().button_minimum, (Size{24.0f, 28.0f}));
        EXPECT_FLOAT_EQ(macos.metrics().button_padding_horizontal, 12.0f);
        EXPECT_FLOAT_EQ(macos.metrics().button_border_width, 1.0f);
        EXPECT_FLOAT_EQ(macos.metrics().corner_radius, 5.0f);
        EXPECT_EQ(macos.metrics().checkbox_box, (Size{14.0f, 14.0f}));
        EXPECT_FLOAT_EQ(macos.metrics().checkbox_outline, 1.0f);
        EXPECT_FLOAT_EQ(macos.metrics().slider_thumb, 22.0f);
        EXPECT_FLOAT_EQ(macos.metrics().slider_thumb_radius, 11.0f);
        EXPECT_FLOAT_EQ(macos.metrics().slider_thumb_shadow, 0.14f);
        EXPECT_EQ(macos.metrics().radio_button_size, (Size{16.0f, 16.0f}));
        EXPECT_FLOAT_EQ(macos.metrics().radio_button_outline, 2.0f);
        EXPECT_EQ(macos.metrics().numeric_stepper_extent, (Size{120.0f, 30.0f}));
        EXPECT_FLOAT_EQ(macos.metrics().numeric_stepper_button_width, 28.0f);
        // a native scrollbar is an overlay thumb, which is what the guide draws (§8.4)
        EXPECT_TRUE(macos.metrics().scrollbar_overlay);
        EXPECT_FLOAT_EQ(macos.metrics().scrollbar_extent, 7.0f);
        EXPECT_FLOAT_EQ(macos.metrics().scrollbar_hover_extent, 11.0f);
        EXPECT_FLOAT_EQ(macos.metrics().scrollbar_overlay_inset, 2.0f);
        // a sidebar row is inset inside the strip, which is what makes it twenty eight tall (§8.4)
        EXPECT_FLOAT_EQ(macos.metrics().tab_row_inset, 2.0f);
        EXPECT_FLOAT_EQ(macos.metrics().tab_row_radius, 6.0f);
        // the hierarchy sizes body copy at thirteen (§8.4)
        EXPECT_FLOAT_EQ(macos.typography().body, 13.0f);
    }

    TEST(ThemePresets, TheMacosPresetCarriesAHairlineBorderAndASubtleFace) {
        // arrange
        const Theme macos = Theme::macos(Accents{}, ColorScheme::Dark);
        // assert the border resolves a real colour rather than none, which is the second layer (§8.4)
        EXPECT_GT(macos.palette().button_border[state_index(ControlState::Normal)].alpha, 0.0f);
        // assert the face is a neutral lift rather than the accent block (§8.4)
        EXPECT_NE(macos.palette().button_plate[state_index(ControlState::Normal)], Accents{}.accent);
        // assert the halo under the ring is the accent dimmed, which is the dual layer (§8.4)
        EXPECT_FLOAT_EQ(macos.palette().focus_ring_outer[state_index(ControlState::Focused)].alpha, 0.45f);
    }

    TEST(ThemePresets, TheMacosPresetPaintsACardAsAContentPlate) {
        // arrange a light and a dark macos theme, because a card is a content plate in both schemes (§8.4)
        const Accents accents;
        const Theme light = Theme::macos(accents, ColorScheme::Light);
        const Theme dark = Theme::macos(accents, ColorScheme::Dark);
        // act the card plate is read by state, which is how a panel resolves its face (§6.1)
        const Color light_plate = light.palette().panel_background[state_index(ControlState::Normal)];
        const Color dark_plate = dark.palette().panel_background[state_index(ControlState::Normal)];
        // assert the light pane is white and the group is a grey plate inside it, which is the native direction (§8.4)
        EXPECT_EQ(light.surface(), Color::rgb(1.0f, 1.0f, 1.0f));
        EXPECT_EQ(light_plate, ThemeBuilder::darken(Color::rgb(1.0f, 1.0f, 1.0f), 0.05f));
        EXPECT_EQ(dark_plate, ThemeBuilder::lighten(accents.surface, 0.10f));
        // assert a card never reuses the neutral button face, because that is what made it read as a control (§8.4)
        EXPECT_NE(light_plate, light.palette().button_plate[state_index(ControlState::Normal)]);
        EXPECT_NE(dark_plate, dark.palette().button_plate[state_index(ControlState::Normal)]);
        // assert a native card strokes no border, because the plate and the whitespace group the content (§8.4)
        EXPECT_FLOAT_EQ(light.metrics().panel_border_width, 0.0f);
        EXPECT_FLOAT_EQ(dark.metrics().panel_border_width, 0.0f);
        // assert a card does not react to a pointer, because a native content plate does not (§8.4)
        for (const ControlState state : {ControlState::Normal, ControlState::Hovered, ControlState::Pressed, ControlState::Focused})
            EXPECT_EQ(light.palette().panel_background[state_index(state)], light_plate);
        // assert a disabled card fades rather than changing its plate, which is what the state means (§6.1)
        EXPECT_FLOAT_EQ(light.palette().panel_background[state_index(ControlState::Disabled)].alpha, 0.5f);
    }

    TEST(ThemePresets, TheMacosPresetPaintsAFieldAsAWell) {
        // arrange a light and a dark macos theme, because a field is a well of its own in both schemes (§8.4)
        const Accents accents;
        const Theme light = Theme::macos(accents, ColorScheme::Light);
        const Theme dark = Theme::macos(accents, ColorScheme::Dark);
        // act
        const Color light_plate = light.palette().text_field_plate[state_index(ControlState::Normal)];
        const Color dark_plate = dark.palette().text_field_plate[state_index(ControlState::Normal)];
        // assert a light field is a white well on the white pane, which is what the hairline is for (§8.4)
        EXPECT_EQ(light_plate, Color::rgb(1.0f, 1.0f, 1.0f));
        EXPECT_EQ(light_plate, light.surface());
        // assert a dark field lifts above the window, which is what keeps it off the grey card layer (§8.4)
        EXPECT_EQ(dark_plate, ThemeBuilder::lighten(accents.surface, 0.04f));
        EXPECT_NE(dark_plate, dark.surface());
        // assert the well is a recess inside the card, because a dark card lifts further than a field (§8.4)
        EXPECT_NE(dark_plate, dark.palette().panel_background[state_index(ControlState::Normal)]);
        // assert the focused field keeps the accent line, which is what marks the active entry (§8.4)
        EXPECT_EQ(light.palette().text_field_border[state_index(ControlState::Focused)], accents.accent);
        // assert the resting field keeps its hairline, because a white well needs an edge on a white card (§8.4)
        EXPECT_GT(light.palette().text_field_border[state_index(ControlState::Normal)].alpha, 0.0f);
    }

    TEST(ThemePresets, TheMacosPresetPaintsItsDefaultControlWithTheAccent) {
        // arrange a macos theme and its accent, which is what a native primary control is filled with (§8.4)
        const Accents accents;
        const Theme theme = Theme::macos(accents, ColorScheme::Light);
        // assert the default plate is the accent while the neutral plate stays grey (§8.4)
        EXPECT_EQ(theme.palette().button_plate_default[state_index(ControlState::Normal)], accents.accent);
        EXPECT_NE(theme.palette().button_plate[state_index(ControlState::Normal)], accents.accent);
        // assert the default label reads white over the accent at every state (§8.4)
        const Color white = Color::rgb(1.0f, 1.0f, 1.0f);
        EXPECT_EQ(theme.palette().button_label_default[state_index(ControlState::Normal)], white);
        EXPECT_EQ(theme.palette().button_label_default[state_index(ControlState::Hovered)], white);
        EXPECT_EQ(theme.palette().button_label_default[state_index(ControlState::Pressed)], white);
        EXPECT_EQ(theme.palette().button_label_default[state_index(ControlState::Focused)], white);
        // assert the disabled label fades rather than leaving a bright caption on a faded plate (§8.4)
        EXPECT_LT(theme.palette().button_label_default[state_index(ControlState::Disabled)].alpha, 1.0f);
        // assert the accent plate strokes no border, because the fill is what separates it from the surface (§8.4)
        EXPECT_FLOAT_EQ(theme.palette().button_border_default[state_index(ControlState::Normal)].alpha, 0.0f);
    }

    TEST(ThemePresets, TheMacosPresetPaintsASidebarSelectionRow) {
        // arrange a macos theme, whose vertical strip reads as a native source list (§8.4)
        const Accents accents;
        const Theme theme = Theme::macos(accents, ColorScheme::Dark);
        // assert the row plate is the accent and the row label reads white over it (§6.1)
        EXPECT_EQ(theme.palette().tab_selection_plate[state_index(ControlState::Normal)], accents.accent);
        EXPECT_EQ(theme.palette().tab_selection_label[state_index(ControlState::Normal)], Color::rgb(1.0f, 1.0f, 1.0f));
        // assert the row is inset inside the strip, which is what leaves the card showing around it (§8.2)
        EXPECT_FLOAT_EQ(theme.metrics().tab_row_inset, 2.0f);
        EXPECT_FLOAT_EQ(theme.metrics().tab_row_radius, 6.0f);
    }

    TEST(ThemePresets, TheMacosPresetPaintsASourceListOnItsOwnPlate) {
        // arrange a light and a dark macos theme, because a sidebar is a surface of its own in both schemes (§8.4)
        const Accents accents;
        const Theme light = Theme::macos(accents, ColorScheme::Light);
        const Theme dark = Theme::macos(accents, ColorScheme::Dark);
        // act
        const Color light_strip = light.palette().tab_strip_background[state_index(ControlState::Normal)];
        const Color dark_strip = dark.palette().tab_strip_background[state_index(ControlState::Normal)];
        // assert a light sidebar is near white, lighter than a group and darker than the pane (§8.4)
        EXPECT_EQ(light_strip, ThemeBuilder::darken(Color::rgb(1.0f, 1.0f, 1.0f), 0.03f));
        EXPECT_GT(light_strip.red, light.palette().panel_background[state_index(ControlState::Normal)].red);
        EXPECT_LT(light_strip.red, light.surface().red);
        // assert a dark sidebar lifts off the surface, which is what keeps the rows readable (§8.4)
        EXPECT_EQ(dark_strip, ThemeBuilder::lighten(accents.surface, 0.06f));
    }

    TEST(ThemePresets, TheFluentPresetKeepsItsGutterAndPaintsAPrimaryControl) {
        // arrange a fluent theme, whose text boxes are wells and whose primary control is the accent (§8.4)
        const Accents accents;
        const Theme light = Theme::fluent(accents, ColorScheme::Light);
        const Theme dark = Theme::fluent(accents, ColorScheme::Dark);
        // assert a fluent field is a white well in light mode and a lift in dark, rather than the window colour (§8.4)
        EXPECT_EQ(light.palette().text_field_plate[state_index(ControlState::Normal)], Color::rgb(1.0f, 1.0f, 1.0f));
        EXPECT_EQ(dark.palette().text_field_plate[state_index(ControlState::Normal)], ThemeBuilder::lighten(accents.surface, 0.10f));
        EXPECT_NE(light.palette().text_field_plate[state_index(ControlState::Normal)], light.surface());
        // assert the fluent well keeps its one point line, which is what separates it from the card (§8.4)
        EXPECT_GT(light.palette().text_field_border[state_index(ControlState::Normal)].alpha, 0.0f);
        // assert the fluent bar still reserves its twelve point gutter, because the language never overlays content (§8.2)
        EXPECT_FALSE(light.metrics().scrollbar_overlay);
        EXPECT_FLOAT_EQ(light.metrics().scrollbar_extent, 12.0f);
        // assert the primary control is the accent while a plain fluent button keeps its neutral face (§8.4)
        EXPECT_EQ(light.palette().button_plate_default[state_index(ControlState::Normal)], accents.accent);
        EXPECT_NE(light.palette().button_plate[state_index(ControlState::Normal)], accents.accent);
        // assert the fluent selection keeps its indicator, because a vertical fluent strip is not a source list (§6.1)
        EXPECT_FLOAT_EQ(light.palette().tab_selection_plate[state_index(ControlState::Normal)].alpha, 0.0f);
    }

    TEST(ThemePresets, TheDerivedPresetPaintsAFieldWellAndAPrimaryPlate) {
        // arrange a derived theme, which is the portable baseline every hand built theme follows (§6.1)
        const Accents accents;
        const Theme light = ThemeBuilder::light(accents);
        const Theme dark = ThemeBuilder::dark(accents);
        // assert a derived entry is a white well in light mode and a lift in dark, which is what a field reads as (§8.4)
        EXPECT_EQ(light.palette().text_field_plate[state_index(ControlState::Normal)], Color::rgb(1.0f, 1.0f, 1.0f));
        EXPECT_EQ(dark.palette().text_field_plate[state_index(ControlState::Normal)], ThemeBuilder::lighten(accents.surface, 0.10f));
        // assert the derived well strokes the shared outline, because a white plate needs an edge to read as one (§8.4)
        EXPECT_GT(light.palette().text_field_border[state_index(ControlState::Normal)].alpha, 0.0f);
        EXPECT_EQ(light.palette().text_field_border[state_index(ControlState::Focused)], accents.accent);
        // assert the primary role is the accent in both schemes, which is where an accent belongs (§8.4)
        EXPECT_EQ(light.palette().button_plate_default[state_index(ControlState::Normal)], accents.accent);
        EXPECT_EQ(dark.palette().button_plate_default[state_index(ControlState::Normal)], accents.accent);
        // assert the primary label stays white over the accent, which is what makes a dialog's OK read (§8.4)
        EXPECT_EQ(light.palette().button_label_default[state_index(ControlState::Normal)], Color::rgb(1.0f, 1.0f, 1.0f));
        // assert every ordinary plate is neutral in both schemes, so an icon button never sits on the accent (§8.4)
        EXPECT_NE(light.palette().button_plate[state_index(ControlState::Normal)], accents.accent);
        EXPECT_NE(dark.palette().button_plate[state_index(ControlState::Normal)], accents.accent);
        // assert the neutral face is read off the surface, which keeps it legible in light and dark (§8.4)
        EXPECT_EQ(light.palette().button_plate[state_index(ControlState::Normal)], ThemeBuilder::darken(accents.surface, 0.03f));
        EXPECT_EQ(dark.palette().button_plate[state_index(ControlState::Normal)], ThemeBuilder::lighten(accents.surface, 0.16f));
        // assert the derived preset keeps its gutter and its indicator, because the macos rules are gated (§8.2)
        EXPECT_FALSE(light.metrics().scrollbar_overlay);
        EXPECT_FLOAT_EQ(light.metrics().scrollbar_extent, 10.0f);
        EXPECT_FLOAT_EQ(light.palette().tab_selection_plate[state_index(ControlState::Normal)].alpha, 0.0f);
    }

    TEST(ThemePresets, EveryPresetSetsASeparateLineNumberColourForBothSchemes) {
        // arrange the light and dark accents the builder derives every preset from (§6.1)
        const Accents light_accents{.surface = Color::rgb(0.925f, 0.925f, 0.930f), .on_surface = Color::rgb(0.18f, 0.18f, 0.20f), .accent = Color::rgb(0.20f, 0.55f, 0.90f), .outline = Color::rgb(0.55f, 0.57f, 0.60f)};
        const Accents dark_accents{.surface = Color::rgb(0.125f, 0.125f, 0.135f), .on_surface = Color::rgb(0.92f, 0.94f, 0.96f), .accent = Color::rgb(0.20f, 0.55f, 0.90f), .outline = Color::rgb(0.42f, 0.44f, 0.48f)};
        // each preset shares the builder's line-number role, which keeps platforms at the same colour contract (§6.1)
        const Theme themes[] = {ThemeBuilder::light(light_accents), ThemeBuilder::dark(dark_accents), Theme::macos(light_accents, ColorScheme::Light), Theme::macos(dark_accents, ColorScheme::Dark), Theme::fluent(light_accents, ColorScheme::Light), Theme::fluent(dark_accents, ColorScheme::Dark), Theme::pro_dark(dark_accents)};
        for (const Theme& theme : themes) {
            // the active number colour follows the text's hue at the dedicated 72 percent strength (§6.1)
            const Color active = theme.palette().text_field_line_number[state_index(ControlState::Normal)];
            const Color text = theme.palette().text_field_text[state_index(ControlState::Normal)];
            EXPECT_EQ(active.red, text.red);
            EXPECT_EQ(active.green, text.green);
            EXPECT_EQ(active.blue, text.blue);
            EXPECT_FLOAT_EQ(active.alpha, 0.72f);
            // the disabled number remains visible but recedes to the disabled role's strength (§6.1)
            EXPECT_FLOAT_EQ(theme.palette().text_field_line_number[state_index(ControlState::Disabled)].alpha, 0.45f);
            // the number no longer inherits the weaker placeholder treatment (§6.1)
            EXPECT_NE(active, theme.palette().text_field_placeholder[state_index(ControlState::Normal)]);
        }
    }

    TEST(ThemePresets, ADerivedCardCarriesItsCaptionInEitherScheme) {
        // arrange light accents matching a light frame, whose caption is the dark text colour (§8.4)
        const Accents light{.surface = Color::rgb(0.925f, 0.925f, 0.930f), .on_surface = Color::rgb(0.18f, 0.18f, 0.20f), .accent = Color::rgb(0.20f, 0.55f, 0.90f), .outline = Color::rgb(0.55f, 0.57f, 0.60f)};
        // arrange dark accents whose caption is the light text colour (§8.4)
        const Accents dark{.surface = Color::rgb(0.125f, 0.125f, 0.135f), .on_surface = Color::rgb(0.92f, 0.94f, 0.96f), .accent = Color::rgb(0.20f, 0.55f, 0.90f), .outline = Color::rgb(0.42f, 0.44f, 0.48f)};
        const Theme light_theme = ThemeBuilder::light(light);
        const Theme dark_theme = ThemeBuilder::dark(dark);
        // assert a light card is a light plate, so the dark caption reads over it (§8.4)
        const Color light_plate = light_theme.palette().panel_background[state_index(ControlState::Normal)];
        EXPECT_EQ(light_plate, ThemeBuilder::control_face(light.surface, ColorScheme::Light));
        EXPECT_GT(light_plate.red, light.on_surface.red);
        EXPECT_GT(light_plate.green, light.on_surface.green);
        EXPECT_GT(light_plate.blue, light.on_surface.blue);
        // assert a dark card lifts off the surface but stays below the light caption (§8.4)
        const Color dark_plate = dark_theme.palette().panel_background[state_index(ControlState::Normal)];
        EXPECT_EQ(dark_plate, ThemeBuilder::control_face(dark.surface, ColorScheme::Dark));
        EXPECT_GT(dark_plate.red, dark.surface.red);
        EXPECT_LT(dark_plate.red, dark.on_surface.red);
        EXPECT_LT(dark_plate.green, dark.on_surface.green);
        EXPECT_LT(dark_plate.blue, dark.on_surface.blue);
        // assert the builder replaced the hardcoded dark default that made the card black (§8.4)
        EXPECT_NE(light_plate, Theme{}.palette().panel_background[state_index(ControlState::Normal)]);
    }

    TEST(ThemePresets, ADerivedCardFillsEveryPlateAndBorderState) {
        // arrange a derived light theme, whose card roles replace the palette defaults (§8.4)
        const Accents accents;
        const Theme theme = ThemeBuilder::light(accents);
        // assert every card state is an opaque plate whose hairline follows the text colour (§8.4)
        const Color normal = theme.palette().panel_background[state_index(ControlState::Normal)];
        EXPECT_FLOAT_EQ(normal.alpha, 1.0f);
        for (const ControlState state : kStates) {
            EXPECT_GT(theme.palette().panel_background[state_index(state)].alpha, 0.0f);
            const Color border = theme.palette().panel_border[state_index(state)];
            EXPECT_GT(border.alpha, 0.0f);
            EXPECT_EQ(Color::rgb(border.red, border.green, border.blue), Color::rgb(accents.on_surface.red, accents.on_surface.green, accents.on_surface.blue));
        }
        // assert the interaction states move off the normal face and the disabled pair fades (§8.4)
        EXPECT_NE(theme.palette().panel_background[state_index(ControlState::Hovered)], normal);
        EXPECT_NE(theme.palette().panel_background[state_index(ControlState::Pressed)], normal);
        EXPECT_LT(theme.palette().panel_background[state_index(ControlState::Disabled)].alpha, 1.0f);
        EXPECT_LT(theme.palette().panel_border[state_index(ControlState::Disabled)].alpha, theme.palette().panel_border[state_index(ControlState::Normal)].alpha);
    }

    TEST(ThemePresets, ADerivedThemeKeepsEveryOrdinaryStateNeutral) {
        // arrange two schemes with a distinctive accent, so a leaked accent is visible (§8.4)
        const Accents accents{.surface = Color::rgb(0.30f, 0.32f, 0.35f), .on_surface = Color::rgb(0.95f, 0.95f, 0.96f), .accent = Color::rgb(0.90f, 0.10f, 0.20f), .outline = Color::rgb(0.50f, 0.52f, 0.55f)};
        const Theme light = ThemeBuilder::light(accents);
        const Theme dark = ThemeBuilder::dark(accents);
        // assert every ordinary state stays off the accent in both schemes (§8.4)
        for (const ControlState state : kStates) {
            EXPECT_NE(light.palette().button_plate[state_index(state)], accents.accent);
            EXPECT_NE(dark.palette().button_plate[state_index(state)], accents.accent);
        }
        // assert the state variants move off the normal face while the disabled one fades (§6.1)
        const Theme themes[] = {light, dark};
        for (const Theme& theme : themes) {
            const Color normal = theme.palette().button_plate[state_index(ControlState::Normal)];
            EXPECT_NE(theme.palette().button_plate[state_index(ControlState::Hovered)], normal);
            EXPECT_NE(theme.palette().button_plate[state_index(ControlState::Pressed)], normal);
            EXPECT_NE(theme.palette().button_plate[state_index(ControlState::Focused)], normal);
            EXPECT_LT(theme.palette().button_plate[state_index(ControlState::Disabled)].alpha, 1.0f);
        }
        // assert the normal face is read off the surface and not the accent (§8.4)
        EXPECT_EQ(light.palette().button_plate[state_index(ControlState::Normal)], ThemeBuilder::darken(accents.surface, 0.03f));
        EXPECT_EQ(dark.palette().button_plate[state_index(ControlState::Normal)], ThemeBuilder::lighten(accents.surface, 0.16f));
    }

    TEST(ThemePresets, ADerivedHoverMovesTheNeutralPlatePerceptiblyInBothSchemes) {
        // arrange accents whose surfaces match their scheme, which is how a light or dark frame is built (§8.4)
        const Accents light{.surface = Color::rgb(0.925f, 0.925f, 0.930f), .on_surface = Color::rgb(0.18f, 0.18f, 0.20f), .accent = Color::rgb(0.20f, 0.55f, 0.90f), .outline = Color::rgb(0.55f, 0.57f, 0.60f)};
        const Accents dark{.surface = Color::rgb(0.125f, 0.125f, 0.135f), .on_surface = Color::rgb(0.92f, 0.94f, 0.96f), .accent = Color::rgb(0.20f, 0.55f, 0.90f), .outline = Color::rgb(0.42f, 0.44f, 0.48f)};
        // act
        const Theme light_theme = ThemeBuilder::light(light);
        const Theme dark_theme = ThemeBuilder::dark(dark);
        // assert a light hover deepens the plate by at least fifteen eight-bit levels (§8.4)
        const Color light_normal = light_theme.palette().button_plate[state_index(ControlState::Normal)];
        const Color light_hovered = light_theme.palette().button_plate[state_index(ControlState::Hovered)];
        EXPECT_GT(light_normal.red - light_hovered.red, 0.06f);
        // assert a dark hover lifts the plate by the same visible margin (§8.4)
        const Color dark_normal = dark_theme.palette().button_plate[state_index(ControlState::Normal)];
        const Color dark_hovered = dark_theme.palette().button_plate[state_index(ControlState::Hovered)];
        EXPECT_GT(dark_hovered.red - dark_normal.red, 0.06f);
    }

    TEST(ThemePresets, ANeutralStateFixLeavesTheDefaultRoleAndNativePlatesAlone) {
        // arrange one accent set, which every preset derives its states from (§8.4)
        const Accents accents;
        // act
        const Theme derived = ThemeBuilder::light(accents);
        const Theme macos = Theme::macos(accents, ColorScheme::Dark);
        const Theme fluent = Theme::fluent(accents, ColorScheme::Light);
        // assert the derived default role still carries the accent at every state (§8.4)
        EXPECT_EQ(derived.palette().button_plate_default[state_index(ControlState::Normal)], accents.accent);
        EXPECT_EQ(derived.palette().button_plate_default[state_index(ControlState::Hovered)], ThemeBuilder::lighten(accents.accent, 0.08f));
        EXPECT_EQ(derived.palette().button_plate_default[state_index(ControlState::Pressed)], ThemeBuilder::darken(accents.accent, 0.12f));
        EXPECT_FLOAT_EQ(derived.palette().button_plate_default[state_index(ControlState::Disabled)].alpha, 0.45f);
        EXPECT_EQ(derived.palette().button_plate_default[state_index(ControlState::Focused)], ThemeBuilder::lighten(accents.accent, 0.04f));
        // assert fluent keeps its unmoving face and its faded disabled plate (§8.4, BDG-10)
        EXPECT_EQ(fluent.palette().button_plate[state_index(ControlState::Hovered)], fluent.palette().button_plate[state_index(ControlState::Normal)]);
        EXPECT_FLOAT_EQ(fluent.palette().button_plate[state_index(ControlState::Disabled)].alpha, 0.5f);
        // assert macos keeps its gentle dark hover and its faded disabled plate (§8.4, BDG-10)
        EXPECT_EQ(macos.palette().button_plate[state_index(ControlState::Hovered)], ThemeBuilder::lighten(ThemeBuilder::control_face(accents.surface, ColorScheme::Dark), 0.05f));
        EXPECT_FLOAT_EQ(macos.palette().button_plate[state_index(ControlState::Disabled)].alpha, 0.45f);
    }

    TEST(ThemePresets, TheDefaultRoleIsACompletePairInTheDerivedPreset) {
        // arrange a derived light theme, whose default control paints the accent (§8.4)
        const Theme theme = ThemeBuilder::light(Accents{});
        // assert the plate and its label are filled in all five states, so the role can be used (§8.4)
        for (const ControlState state : kStates) {
            EXPECT_GT(theme.palette().button_plate_default[state_index(state)].alpha, 0.0f);
            EXPECT_GT(theme.palette().button_label_default[state_index(state)].alpha, 0.0f);
            EXPECT_FLOAT_EQ(theme.palette().button_border_default[state_index(state)].alpha, 0.0f);
        }
        // assert the disabled label fades rather than staying bright over a faded plate (§8.4)
        EXPECT_LT(theme.palette().button_label_default[state_index(ControlState::Disabled)].alpha, 1.0f);
    }

    TEST(ThemePresets, ProDarkClearsEveryDefaultRoleStateAfterTheBuilderFillsIt) {
        // arrange a derived theme and a pro tool theme from the same accents (§8.4)
        const Accents accents;
        const Theme derived = ThemeBuilder::dark(accents);
        const Theme pro = Theme::pro_dark(accents);
        // assert the builder filled all five states while the tool preset cleared them again (§8.4)
        for (const ControlState state : kStates) {
            EXPECT_GT(derived.palette().button_plate_default[state_index(state)].alpha, 0.0f);
            EXPECT_FLOAT_EQ(pro.palette().button_plate_default[state_index(state)].alpha, 0.0f);
            EXPECT_FLOAT_EQ(pro.palette().button_label_default[state_index(state)].alpha, 0.0f);
        }
    }

    TEST(ThemePresets, TheProDarkPresetKeepsItsFieldOnTheSurface) {
        // arrange a tool theme, which separates through contrast rather than through a well (§8.4)
        const Accents accents;
        const Theme theme = Theme::pro_dark(accents);
        // assert the field sits on the surface while the default control role stays empty (§8.4)
        EXPECT_EQ(theme.palette().text_field_plate[state_index(ControlState::Normal)], accents.surface);
        EXPECT_FLOAT_EQ(theme.palette().button_plate_default[state_index(ControlState::Normal)].alpha, 0.0f);
    }

    TEST(ThemePresets, TheFluentPresetSizesAControlToTheLanguage) {
        // arrange
        const Theme fluent = Theme::fluent(Accents{}, ColorScheme::Light);
        // assert the control metrics are the ones the windows language names (§8.4)
        EXPECT_EQ(fluent.metrics().button_minimum, (Size{24.0f, 32.0f}));
        EXPECT_FLOAT_EQ(fluent.metrics().corner_radius, 4.0f);
        EXPECT_FLOAT_EQ(fluent.metrics().checkbox_outline, 1.5f);
        EXPECT_FLOAT_EQ(fluent.metrics().slider_tick_length, 4.0f);
        EXPECT_EQ(fluent.metrics().radio_button_size, (Size{18.0f, 18.0f}));
        EXPECT_FLOAT_EQ(fluent.metrics().radio_button_outline, 1.5f);
        EXPECT_EQ(fluent.metrics().numeric_stepper_extent, (Size{140.0f, 32.0f}));
        EXPECT_FLOAT_EQ(fluent.typography().body, 14.0f);
    }

    TEST(ThemePresets, TheProDarkPresetKeepsTheToolComp) {
        // arrange
        const Theme pro_dark = Theme::pro_dark(Accents{});
        // assert the control metrics are the ones a tool surface sizes (§8.4)
        EXPECT_EQ(pro_dark.metrics().button_minimum, (Size{24.0f, 24.0f}));
        EXPECT_FLOAT_EQ(pro_dark.metrics().button_padding_horizontal, 8.0f);
        EXPECT_EQ(pro_dark.metrics().radio_button_size, (Size{16.0f, 16.0f}));
        EXPECT_FLOAT_EQ(pro_dark.metrics().radio_button_outline, 1.0f);
        EXPECT_EQ(pro_dark.metrics().numeric_stepper_extent, (Size{120.0f, 28.0f}));
        // assert the face lifts off the surface, which is the contrast a tool separates with (§8.4)
        EXPECT_GT(pro_dark.palette().button_plate[state_index(ControlState::Normal)].red, Accents{}.surface.red);
    }

    TEST(ThemePresets, TheDerivedDarkTrackIsANeutralGroove) {
        // arrange the default accents, because the issue measured the derived dark palette against them (§6.1)
        const Accents accents;
        const Theme dark = ThemeBuilder::dark(accents);
        // act
        const Color track = dark.palette().progress_bar_track[state_index(ControlState::Normal)];
        // assert the groove is the surface lift rather than a second accent, which made the bar read as full (§6.1)
        EXPECT_EQ(track, ThemeBuilder::lighten(accents.surface, 0.12f));
        EXPECT_NE(track, ThemeBuilder::lighten(accents.accent, 0.05f));
        // assert the state variants move off that neutral groove, so a hover and a press still read (§6.1)
        EXPECT_EQ(dark.palette().progress_bar_track[state_index(ControlState::Hovered)], ThemeBuilder::lighten(track, 0.08f));
        EXPECT_EQ(dark.palette().progress_bar_track[state_index(ControlState::Pressed)], ThemeBuilder::darken(track, 0.15f));
        EXPECT_EQ(dark.palette().progress_bar_track[state_index(ControlState::Focused)], track);
        // assert a disabled groove fades rather than changing its colour, which is what the disabled state means (§6.1)
        EXPECT_FLOAT_EQ(dark.palette().progress_bar_track[state_index(ControlState::Disabled)].alpha, 0.5f);
    }

    TEST(ThemePresets, TheDerivedLightTrackStaysOutlineDerived) {
        // arrange the default accents, because the light scheme was already visible before the fix (§6.1)
        const Accents accents;
        const Theme light = ThemeBuilder::light(accents);
        // act
        const Color track = light.palette().progress_bar_track[state_index(ControlState::Normal)];
        // assert the light groove stays the outline darkened, so a palette change cannot quietly replace it (§6.1)
        EXPECT_EQ(track, ThemeBuilder::darken(accents.outline, 0.30f));
        // assert the state variants move off that groove, so a hover and a press still read (§6.1)
        EXPECT_EQ(light.palette().progress_bar_track[state_index(ControlState::Hovered)], ThemeBuilder::lighten(track, 0.08f));
        EXPECT_EQ(light.palette().progress_bar_track[state_index(ControlState::Pressed)], ThemeBuilder::darken(track, 0.15f));
        EXPECT_EQ(light.palette().progress_bar_track[state_index(ControlState::Focused)], track);
    }

    TEST(ThemePresets, EveryPresetSharesTheSliderGrooveWithTheProgressBar) {
        // arrange every shipped preset in both schemes, because an overridden groove must copy the other (§8.4)
        const Accents accents;
        const Theme themes[] = {ThemeBuilder::light(accents), ThemeBuilder::dark(accents), Theme::macos(accents, ColorScheme::Light), Theme::macos(accents, ColorScheme::Dark), Theme::fluent(accents, ColorScheme::Light), Theme::fluent(accents, ColorScheme::Dark), Theme::pro_dark(accents)};
        // assert all five states of the progress track follow the slider groove, so the two can never drift (§6.1)
        for (const Theme& theme : themes) {
            for (const ControlState state : kStates)
                EXPECT_EQ(theme.palette().progress_bar_track[state_index(state)], theme.palette().slider_track[state_index(state)]);
        }
    }

    TEST(ThemePresets, EveryControllerPresetCarriesTheSharedGroove) {
        // arrange every preset the controller can build, because an application installs its theme through it (§8.4)
        const ThemePreset presets[] = {ThemePreset::Derived, ThemePreset::Macos, ThemePreset::Fluent, ThemePreset::ProDark};
        // assert both schemes of every preset carry the slider groove on the progress track (§6.1)
        for (const ThemePreset preset : presets) {
            ThemeController controller(Accents{}, preset);
            for (const ColorScheme scheme : {ColorScheme::Light, ColorScheme::Dark}) {
                controller.set_scheme(scheme);
                for (const ControlState state : kStates)
                    EXPECT_EQ(controller.theme().palette().progress_bar_track[state_index(state)], controller.theme().palette().slider_track[state_index(state)]);
            }
        }
    }

    TEST(ThemePresets, TheProgressTrackContrastsTheFillInBothSchemes) {
        // arrange every shipped preset in both schemes, because a visible groove is the point of the token (§8.4)
        const Accents accents;
        const Theme themes[] = {ThemeBuilder::light(accents), ThemeBuilder::dark(accents), Theme::macos(accents, ColorScheme::Light), Theme::macos(accents, ColorScheme::Dark), Theme::fluent(accents, ColorScheme::Light), Theme::fluent(accents, ColorScheme::Dark), Theme::pro_dark(accents)};
        // act the WCAG contrast resolves from each resolved track and fill pair (§8.4)
        const auto contrast = [](const Color& first, const Color& second) {
            // a channel is linearised before it contributes luminance, which is how WCAG measures a ratio (§8.4)
            const auto channel = [](float value) { return value <= 0.04045f ? value / 12.92f : static_cast<float>(std::pow((value + 0.055f) / 1.055f, 2.4f)); };
            // the luminance weights the three linear channels, which is the standard relative luminance (§8.4)
            const auto luminance = [&channel](const Color& color) { return 0.2126f * channel(color.red) + 0.7152f * channel(color.green) + 0.0722f * channel(color.blue); };
            // the ratio divides the brighter luminance by the darker one, offset by the WCAG constant (§8.4)
            const float bright = std::max(luminance(first), luminance(second));
            const float dark = std::min(luminance(first), luminance(second));
            return (bright + 0.05f) / (dark + 0.05f);
        };
        // assert every normal groove stays a visible step from the fill, which the defect failed at 1.07:1 (§8.4)
        for (const Theme& theme : themes) {
            const Color track = theme.palette().progress_bar_track[state_index(ControlState::Normal)];
            const Color fill = theme.palette().progress_bar_fill[state_index(ControlState::Normal)];
            EXPECT_GE(contrast(track, fill), 1.2f);
            // assert the groove stays neutral by channel range, because a saturated track is a second accent (§6.1)
            EXPECT_LE(std::max(track.red, std::max(track.green, track.blue)) - std::min(track.red, std::min(track.green, track.blue)), 0.10f);
        }
        // assert the derived dark groove keeps a strong step, because the neutral lift is that scheme's fix (§8.4)
        const Theme dark = ThemeBuilder::dark(accents);
        EXPECT_GE(contrast(dark.palette().progress_bar_track[state_index(ControlState::Normal)], dark.palette().progress_bar_fill[state_index(ControlState::Normal)]), 3.0f);
    }

    TEST(ThemeTypography, ARoleSizeRoundTrips) {
        // arrange
        Theme theme;
        // act
        theme.set_role_font_size(TextRole::Caption, 9.5f);
        theme.set_secondary_opacity(0.5f);
        // assert the hierarchy carries the writes, because a role resolves through it (§8.4)
        EXPECT_FLOAT_EQ(theme.typography().caption, 9.5f);
        EXPECT_FLOAT_EQ(theme.typography().secondary_opacity, 0.5f);
    }

    TEST(ThemeTypography, TheSecondLayersDefaultToInvisible) {
        // arrange
        Theme theme;
        // assert every new layer is silent by default, so no theme changes any widget until it decides (§8.4)
        EXPECT_FLOAT_EQ(theme.palette().slider_fill[state_index(ControlState::Normal)].alpha, 0.0f);
        EXPECT_FLOAT_EQ(theme.palette().button_border[state_index(ControlState::Normal)].alpha, 0.0f);
        EXPECT_FLOAT_EQ(theme.palette().focus_ring_outer[state_index(ControlState::Focused)].alpha, 0.0f);
        // assert the default control and the selection row are silent too, because a preset fills them (§8.4)
        EXPECT_FLOAT_EQ(theme.palette().button_plate_default[state_index(ControlState::Normal)].alpha, 0.0f);
        EXPECT_FLOAT_EQ(theme.palette().button_label_default[state_index(ControlState::Normal)].alpha, 0.0f);
        EXPECT_FLOAT_EQ(theme.palette().button_border_default[state_index(ControlState::Normal)].alpha, 0.0f);
        EXPECT_FLOAT_EQ(theme.palette().tab_selection_plate[state_index(ControlState::Normal)].alpha, 0.0f);
        EXPECT_FLOAT_EQ(theme.palette().tab_selection_label[state_index(ControlState::Normal)].alpha, 0.0f);
        // assert the native metric tokens are silent by default too (§8.4)
        EXPECT_FLOAT_EQ(theme.metrics().button_padding_horizontal, 0.0f);
        EXPECT_FLOAT_EQ(theme.metrics().button_border_width, 0.0f);
        EXPECT_FLOAT_EQ(theme.metrics().checkbox_glyph_stroke, 0.0f);
        EXPECT_FLOAT_EQ(theme.metrics().slider_thumb_shadow, 0.0f);
        EXPECT_FLOAT_EQ(theme.metrics().slider_tick_length, 0.0f);
        EXPECT_FALSE(theme.metrics().scrollbar_overlay);
        EXPECT_FLOAT_EQ(theme.metrics().scrollbar_hover_extent, 0.0f);
        EXPECT_FLOAT_EQ(theme.metrics().scrollbar_overlay_inset, 0.0f);
        EXPECT_FLOAT_EQ(theme.metrics().tab_row_inset, 0.0f);
        EXPECT_FLOAT_EQ(theme.metrics().tab_row_radius, 0.0f);
    }

    TEST(Theme, TheMenuTokensRoundTripAndFollowThePresets) {
        // arrange a theme whose menu tokens and palette roles are written directly (§8.2, §6.1)
        Theme theme;
        const Color plate{0.1f, 0.2f, 0.3f, 0.4f};
        const Color rule{0.4f, 0.5f, 0.6f, 0.7f};
        // act
        theme.set_menu_gutter(24.0f);
        theme.set_menu_icon_size(18.0f);
        theme.set_menu_check_size(14.0f);
        theme.set_menu_check_stroke(2.5f);
        theme.set_menu_accelerator_gap(28.0f);
        theme.set_menu_item_radius(6.0f);
        theme.set_menu_submenu_arrow(12.0f);
        theme.set_menu_scroll_arrow(8.0f);
        theme.set_menu_item_plate(plate);
        theme.set_menu_item_plate(ControlState::Hovered, plate);
        theme.set_menu_separator(rule);
        // assert every token lands in its slot (§8.2)
        EXPECT_FLOAT_EQ(theme.metrics().menu_gutter, 24.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_icon_size, 18.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_check_size, 14.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_check_stroke, 2.5f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_accelerator_gap, 28.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_item_radius, 6.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_submenu_arrow, 12.0f);
        EXPECT_FLOAT_EQ(theme.metrics().menu_scroll_arrow, 8.0f);
        // assert the palette roles answer the normal, state and rule entries (§6.1)
        EXPECT_EQ(theme.palette().menu_item_plate[state_index(ControlState::Normal)], plate);
        EXPECT_EQ(theme.palette().menu_item_plate[state_index(ControlState::Hovered)], plate);
        EXPECT_EQ(theme.palette().menu_separator, rule);
        // act the three presets shape their own menu proportion and accent wash (§8.4)
        const Accents accents{};
        const Theme macos = Theme::macos(accents, ColorScheme::Light);
        const Theme fluent = Theme::fluent(accents, ColorScheme::Light);
        const Theme pro = Theme::pro_dark(accents);
        // assert the preset metric families are the ones each design language sizes (§8.4)
        EXPECT_FLOAT_EQ(macos.metrics().menu_gutter, 18.0f);
        EXPECT_FLOAT_EQ(fluent.metrics().menu_gutter, 24.0f);
        EXPECT_FLOAT_EQ(pro.metrics().menu_gutter, 18.0f);
        // assert the hover plate is the preset accent at the preset alpha (§6.1)
        EXPECT_EQ(macos.palette().menu_item_plate[state_index(ControlState::Hovered)], Color::rgba(accents.accent.red, accents.accent.green, accents.accent.blue, 0.14f));
        EXPECT_EQ(fluent.palette().menu_item_plate[state_index(ControlState::Hovered)], Color::rgba(accents.accent.red, accents.accent.green, accents.accent.blue, 0.12f));
        EXPECT_EQ(pro.palette().menu_item_plate[state_index(ControlState::Hovered)], Color::rgba(accents.accent.red, accents.accent.green, accents.accent.blue, 0.16f));
        // assert the separator is the preset line at the preset alpha (§6.1)
        EXPECT_EQ(macos.palette().menu_separator, Color::rgba(accents.on_surface.red, accents.on_surface.green, accents.on_surface.blue, 0.22f));
        EXPECT_EQ(fluent.palette().menu_separator, Color::rgba(accents.on_surface.red, accents.on_surface.green, accents.on_surface.blue, 0.16f));
        EXPECT_EQ(pro.palette().menu_separator, Color::rgba(accents.on_surface.red, accents.on_surface.green, accents.on_surface.blue, 0.18f));
    }

    TEST(Theme, TheMacosPresetLeavesTheCardCastToTheWindowServer) {
        // arrange the two native presets, which are the platforms that differ on a popup shadow (§8.4)
        const Theme macos = Theme::macos(Accents{}, ColorScheme::Light);
        const Theme fluent = Theme::fluent(Accents{}, ColorScheme::Light);
        // act assert the window server shadows the macos panel while the fluent card casts its own (§6.2)
        EXPECT_FALSE(macos.metrics().panel_shadow.casts());
        EXPECT_TRUE(fluent.metrics().panel_shadow.casts());
    }
} // namespace albor
