#include <initializer_list>

#include "albor/style/theme_builder.h"

namespace albor
{
    Color ThemeBuilder::lighten(Color value, float amount) {
        // each channel moves toward one by the amount, which is what a hover reads as (§6.1)
        return Color::rgba(value.red + (1.0f - value.red) * amount, value.green + (1.0f - value.green) * amount, value.blue + (1.0f - value.blue) * amount, value.alpha);
    }

    Color ThemeBuilder::darken(Color value, float amount) {
        // each channel moves toward zero by the amount, which is what a press reads as (§6.1)
        return Color::rgba(value.red * (1.0f - amount), value.green * (1.0f - amount), value.blue * (1.0f - amount), value.alpha);
    }

    Color ThemeBuilder::control_face(const Color& surface, ColorScheme scheme) {
        // a dark face lifts off the surface and a light face steps down, which is the neutral direction (§8.4)
        return scheme == ColorScheme::Dark ? lighten(surface, 0.16f) : darken(surface, 0.03f);
    }

    void ThemeBuilder::apply_accent_default(Theme& theme, const Color& accent) {
        // the plate is the accent at the five states every plate carries (§8.4)
        theme.set_button_plate_default(ControlState::Normal, accent);
        theme.set_button_plate_default(ControlState::Hovered, ThemeBuilder::lighten(accent, 0.08f));
        theme.set_button_plate_default(ControlState::Pressed, ThemeBuilder::darken(accent, 0.12f));
        theme.set_button_plate_default(ControlState::Disabled, Color::rgba(accent.red, accent.green, accent.blue, 0.45f));
        theme.set_button_plate_default(ControlState::Focused, ThemeBuilder::lighten(accent, 0.04f));
        // the label is white over the accent at every state, dimmed when the plate refuses input (§8.4)
        const Color label = Color::rgb(1.0f, 1.0f, 1.0f);
        theme.set_button_label_default(ControlState::Normal, label);
        theme.set_button_label_default(ControlState::Hovered, label);
        theme.set_button_label_default(ControlState::Pressed, label);
        theme.set_button_label_default(ControlState::Disabled, Color::rgba(label.red, label.green, label.blue, 0.55f));
        theme.set_button_label_default(ControlState::Focused, label);
        // an accent plate carries no border, because the fill is what separates it from the surface (§8.4)
        for (const ControlState state : {ControlState::Normal, ControlState::Hovered, ControlState::Pressed, ControlState::Disabled, ControlState::Focused})
            theme.set_button_border_default(state, Color::rgba(0.0f, 0.0f, 0.0f, 0.0f));
    }

    Theme ThemeBuilder::build(const Accents& accents, ColorScheme scheme) {
        // the theme starts from the defaults, so an untouched role keeps a sane value (§6.1)
        Theme theme;
        // the surface is the one the accents chose, because everything else is read against it (§6.1)
        const Color surface = accents.surface;
        // the text is the one the accents chose, because it is the value with the most contrast (§6.1)
        const Color on_surface = accents.on_surface;
        // the accent is the one the accents chose, because it is where the states come from (§6.1)
        const Color accent = accents.accent;
        // the outline is the one the accents chose, because it reads as a line rather than a plate (§6.1)
        const Color outline = accents.outline;

        // on a dark surface a hover lifts toward the text colour and a press sinks (§6.1)
        const Color plate_hovered = scheme == ColorScheme::Dark ? lighten(accent, 0.12f) : lighten(accent, 0.08f);
        // the press always sinks, because pressing in is the direction the pointer reads (§6.1)
        const Color plate_pressed = darken(accent, 0.25f);
        // the disabled accent is at half strength, which is the fade an accent role carries (§6.1)
        const Color plate_disabled = Color::rgba(accent.red, accent.green, accent.blue, 0.45f);

        // an ordinary button carries a neutral face, which leaves the accent for the primary role (§8.4)
        const Color face = control_face(surface, scheme);
        // a hover lifts a dark face and deepens a light one, so the delta stays visible in both schemes (§8.4)
        const Color face_hovered = scheme == ColorScheme::Dark ? lighten(face, 0.12f) : darken(face, 0.10f);
        // a press sinks by the same step as a filled accent plate (§6.1)
        const Color face_pressed = darken(face, 0.25f);
        // the disabled face fades to half strength, which is how a refused control reads (§6.1)
        const Color face_disabled = Color::rgba(face.red, face.green, face.blue, 0.45f);

        // the four states of an ordinary plate are one decision rather than four literals (§6.1)
        theme.set_button_plate(ControlState::Normal, face);
        theme.set_button_plate(ControlState::Hovered, face_hovered);
        theme.set_button_plate(ControlState::Pressed, face_pressed);
        theme.set_button_plate(ControlState::Disabled, face_disabled);
        // a focused plate is the face lifted a hair, because the ring carries the signal (§6.1)
        theme.set_button_plate(ControlState::Focused, lighten(face, 0.04f));
        // the label sits on the neutral face, so it is the readable text colour at every state (§8.4)
        theme.set_button_label(ControlState::Normal, on_surface);
        theme.set_button_label(ControlState::Hovered, on_surface);
        theme.set_button_label(ControlState::Pressed, on_surface);
        theme.set_button_label(ControlState::Disabled, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.5f));
        // a focus does not change the label, because the ring already says the control takes keys (§6.1)
        theme.set_button_label(ControlState::Focused, on_surface);
        // a primary control keeps the accent plate, which the neutral face cannot carry (§8.4)
        apply_accent_default(theme, accent);

        // a check box plate is the accent at four states, which is the fill an accent role takes (§8.4)
        theme.set_checkbox_fill(ControlState::Normal, accent);
        theme.set_checkbox_fill(ControlState::Hovered, plate_hovered);
        theme.set_checkbox_fill(ControlState::Pressed, plate_pressed);
        theme.set_checkbox_fill(ControlState::Disabled, plate_disabled);
        theme.set_checkbox_fill(ControlState::Focused, lighten(accent, 0.04f));
        // an outline reads as a line, so its hover lifts and its press sinks (§6.1)
        theme.set_checkbox_outline(ControlState::Normal, outline);
        theme.set_checkbox_outline(ControlState::Hovered, lighten(outline, 0.12f));
        theme.set_checkbox_outline(ControlState::Pressed, darken(outline, 0.25f));
        theme.set_checkbox_outline(ControlState::Disabled, Color::rgba(outline.red, outline.green, outline.blue, 0.5f));
        theme.set_checkbox_outline(ControlState::Focused, lighten(outline, 0.08f));

        // a track is a neutral groove, so a dark one lifts off the surface while a light one steps off the outline (§6.1)
        const Color track = scheme == ColorScheme::Dark ? lighten(surface, 0.12f) : darken(outline, 0.30f);
        theme.set_slider_track(ControlState::Normal, track);
        theme.set_slider_track(ControlState::Hovered, lighten(track, 0.08f));
        theme.set_slider_track(ControlState::Pressed, darken(track, 0.15f));
        theme.set_slider_track(ControlState::Disabled, Color::rgba(track.red, track.green, track.blue, 0.5f));
        theme.set_slider_track(ControlState::Focused, track);
        // the thumb reads white on a light surface, because a native knob is not the text colour (§8.4)
        const Color thumb = scheme == ColorScheme::Light ? Color::rgb(1.0f, 1.0f, 1.0f) : on_surface;
        theme.set_slider_thumb(ControlState::Normal, thumb);
        theme.set_slider_thumb(ControlState::Hovered, thumb);
        theme.set_slider_thumb(ControlState::Pressed, scheme == ColorScheme::Light ? Color::rgba(1.0f, 1.0f, 1.0f, 0.9f) : lighten(on_surface, 0.15f));
        theme.set_slider_thumb(ControlState::Disabled, Color::rgba(thumb.red, thumb.green, thumb.blue, 0.45f));
        theme.set_slider_thumb(ControlState::Focused, thumb);

        // a progress bar shares the slider track, because both show travel against the same surface (§6.1)
        theme.set_progress_bar_track(ControlState::Normal, track);
        theme.set_progress_bar_track(ControlState::Hovered, lighten(track, 0.08f));
        theme.set_progress_bar_track(ControlState::Pressed, darken(track, 0.15f));
        theme.set_progress_bar_track(ControlState::Disabled, Color::rgba(track.red, track.green, track.blue, 0.5f));
        theme.set_progress_bar_track(ControlState::Focused, track);
        // the progress itself is the accent at four states, which is the same decision as a plate (§6.1)
        theme.set_progress_bar_fill(ControlState::Normal, accent);
        theme.set_progress_bar_fill(ControlState::Hovered, plate_hovered);
        theme.set_progress_bar_fill(ControlState::Pressed, plate_pressed);
        theme.set_progress_bar_fill(ControlState::Disabled, plate_disabled);
        theme.set_progress_bar_fill(ControlState::Focused, lighten(accent, 0.04f));

        // an unselected tab label sits dimmer than the page text, because the chosen tab is what reads (§6.1)
        theme.set_tab_label(ControlState::Normal, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.70f));
        theme.set_tab_label(ControlState::Hovered, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.88f));
        theme.set_tab_label(ControlState::Pressed, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.60f));
        theme.set_tab_label(ControlState::Disabled, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.35f));
        theme.set_tab_label(ControlState::Focused, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.70f));
        // the selected label and indicator carry the accent, which is the page the user is reading (§6.1)
        theme.set_tab_label_selected(ControlState::Normal, accent);
        theme.set_tab_label_selected(ControlState::Hovered, plate_hovered);
        theme.set_tab_label_selected(ControlState::Pressed, plate_pressed);
        theme.set_tab_label_selected(ControlState::Disabled, plate_disabled);
        theme.set_tab_label_selected(ControlState::Focused, lighten(accent, 0.04f));
        theme.set_tab_indicator(ControlState::Normal, accent);
        theme.set_tab_indicator(ControlState::Hovered, plate_hovered);
        theme.set_tab_indicator(ControlState::Pressed, plate_pressed);
        theme.set_tab_indicator(ControlState::Disabled, plate_disabled);
        theme.set_tab_indicator(ControlState::Focused, lighten(accent, 0.04f));

        // a plain label has no press of its own, so only its disabled variant differs (§6.1)
        theme.set_label_foreground(ControlState::Normal, on_surface);
        theme.set_label_foreground(ControlState::Hovered, on_surface);
        theme.set_label_foreground(ControlState::Pressed, on_surface);
        theme.set_label_foreground(ControlState::Disabled, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.45f));
        theme.set_label_foreground(ControlState::Focused, on_surface);

        // an editable field draws the surface text, which is the value the contrast is chosen for (§6.1)
        theme.set_text_field_text(ControlState::Normal, on_surface);
        theme.set_text_field_text(ControlState::Hovered, on_surface);
        theme.set_text_field_text(ControlState::Pressed, on_surface);
        theme.set_text_field_text(ControlState::Disabled, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.45f));
        theme.set_text_field_text(ControlState::Focused, on_surface);
        // a placeholder sits de-emphasised, so it draws the text colour at half strength (§6.1)
        theme.set_text_field_placeholder(ControlState::Normal, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.55f));
        theme.set_text_field_placeholder(ControlState::Hovered, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.62f));
        theme.set_text_field_placeholder(ControlState::Pressed, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.55f));
        theme.set_text_field_placeholder(ControlState::Disabled, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.35f));
        theme.set_text_field_placeholder(ControlState::Focused, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.55f));
        // line numbers remain secondary but clearer than a placeholder (§6.1)
        theme.set_text_field_line_number(ControlState::Normal, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.72f));
        theme.set_text_field_line_number(ControlState::Hovered, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.72f));
        theme.set_text_field_line_number(ControlState::Pressed, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.72f));
        theme.set_text_field_line_number(ControlState::Disabled, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.45f));
        theme.set_text_field_line_number(ControlState::Focused, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.72f));
        // a caret reads as a bar of the text itself, so it follows the same family (§6.1)
        theme.set_text_field_caret(ControlState::Normal, on_surface);
        theme.set_text_field_caret(ControlState::Hovered, lighten(on_surface, 0.1f));
        theme.set_text_field_caret(ControlState::Pressed, on_surface);
        theme.set_text_field_caret(ControlState::Disabled, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, 0.4f));
        theme.set_text_field_caret(ControlState::Focused, on_surface);
        // a derived field is a white well in light mode and a lift in dark, which is what an entry reads as (§8.4)
        const Color well = scheme == ColorScheme::Dark ? lighten(surface, 0.10f) : Color::rgb(1.0f, 1.0f, 1.0f);
        theme.set_text_field_plate(ControlState::Normal, well);
        theme.set_text_field_plate(ControlState::Hovered, well);
        theme.set_text_field_plate(ControlState::Pressed, well);
        theme.set_text_field_plate(ControlState::Disabled, Color::rgba(well.red, well.green, well.blue, 0.5f));
        theme.set_text_field_plate(ControlState::Focused, well);
        // a derived entry strokes the shared outline, which is what keeps a white well visible on a light surface (§8.4)
        theme.set_text_field_border(ControlState::Normal, Color::rgba(outline.red, outline.green, outline.blue, 0.35f));
        theme.set_text_field_border(ControlState::Hovered, Color::rgba(outline.red, outline.green, outline.blue, 0.45f));
        theme.set_text_field_border(ControlState::Pressed, Color::rgba(outline.red, outline.green, outline.blue, 0.35f));
        theme.set_text_field_border(ControlState::Disabled, Color::rgba(outline.red, outline.green, outline.blue, 0.18f));
        // a focused entry carries the accent line, which is the mark every preset shares (§8.4)
        theme.set_text_field_border(ControlState::Focused, accent);
        // a selection sits behind the value, so it is the accent at a strength that leaves the text readable (§6.1)
        theme.set_text_field_selection(ControlState::Normal, Color::rgba(accent.red, accent.green, accent.blue, 0.35f));
        theme.set_text_field_selection(ControlState::Hovered, Color::rgba(accent.red, accent.green, accent.blue, 0.42f));
        theme.set_text_field_selection(ControlState::Pressed, Color::rgba(accent.red, accent.green, accent.blue, 0.40f));
        theme.set_text_field_selection(ControlState::Disabled, Color::rgba(accent.red, accent.green, accent.blue, 0.30f));
        theme.set_text_field_selection(ControlState::Focused, Color::rgba(accent.red, accent.green, accent.blue, 0.38f));

        // the ring is the accent at the states a pointer can be in, so the ring agrees with the plate it surrounds (§6.1)
        theme.set_focus_ring(ControlState::Normal, Color::rgba(accent.red, accent.green, accent.blue, 0.0f));
        theme.set_focus_ring(ControlState::Hovered, accent);
        theme.set_focus_ring(ControlState::Pressed, darken(accent, 0.25f));
        theme.set_focus_ring(ControlState::Disabled, Color::rgba(accent.red, accent.green, accent.blue, 0.35f));
        theme.set_focus_ring(ControlState::Focused, accent);

        // a canvas plate is the surface lifted off the frame, so its states move against the surface (§6.1)
        const Color canvas_plate = lighten(surface, 0.04f);
        theme.set_canvas_background(ControlState::Normal, canvas_plate);
        theme.set_canvas_background(ControlState::Hovered, lighten(canvas_plate, 0.06f));
        theme.set_canvas_background(ControlState::Pressed, darken(canvas_plate, 0.12f));
        theme.set_canvas_background(ControlState::Disabled, Color::rgba(canvas_plate.red, canvas_plate.green, canvas_plate.blue, 0.5f));
        theme.set_canvas_background(ControlState::Focused, lighten(canvas_plate, 0.03f));

        // a derived card steps off the surface, which is the plate a dark caption reads over in light (§8.4)
        const Color card = control_face(surface, scheme);
        theme.set_panel_background(ControlState::Normal, card);
        theme.set_panel_background(ControlState::Hovered, scheme == ColorScheme::Dark ? lighten(card, 0.05f) : darken(card, 0.02f));
        theme.set_panel_background(ControlState::Pressed, darken(card, 0.08f));
        theme.set_panel_background(ControlState::Disabled, Color::rgba(card.red, card.green, card.blue, 0.5f));
        theme.set_panel_background(ControlState::Focused, card);
        // a hairline of the text colour separates a card without painting a native frame (§8.4)
        const Color card_line = Color::rgba(on_surface.red, on_surface.green, on_surface.blue, scheme == ColorScheme::Dark ? 0.12f : 0.22f);
        theme.set_panel_border(ControlState::Normal, card_line);
        theme.set_panel_border(ControlState::Hovered, card_line);
        theme.set_panel_border(ControlState::Pressed, card_line);
        theme.set_panel_border(ControlState::Disabled, Color::rgba(on_surface.red, on_surface.green, on_surface.blue, scheme == ColorScheme::Dark ? 0.06f : 0.10f));
        theme.set_panel_border(ControlState::Focused, card_line);
        // a floating card lifts off the surface with a soft cast, which is what a popup reads as (§6.2)
        theme.set_panel_shadow(Shadow{Color::rgba(0.0f, 0.0f, 0.0f, 0.32f), Point{.x = 0.0f, .y = 2.0f}, 6.0f});

        // the surface is offered so an application can read it back, which a frame background needs (§6.1)
        theme.set_surface(surface);
        // hand back the fully derived palette (§6.1)
        return theme;
    }

    Theme ThemeBuilder::light(const Accents& accents) {
        // a light theme is the same derivation with the light scheme (§6.1)
        return build(accents, ColorScheme::Light);
    }

    Theme ThemeBuilder::dark(const Accents& accents) {
        // a dark theme is the same derivation with the dark scheme (§6.1)
        return build(accents, ColorScheme::Dark);
    }
} // namespace albor
