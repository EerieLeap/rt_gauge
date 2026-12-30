# Widget appearance

Colors, whole-widget opacity, visibility, and event-processing activity are
independent. Existing configurations without appearance overrides keep their
normal appearance. Widgets animate only when explicitly configured. Use `OvalIcon`
with equal `WIDTH_PX` and `HEIGHT_PX` values for a circular indicator; blinking is
configured through the shared widget animation properties.

## Configure RGBA and opacity

Use `std::pmr::string` colors in the exact format `#RRGGBBAA`. The final byte is
required alpha: `00` is transparent, `80` is approximately half coverage, and
`FF` is opaque. Uppercase and lowercase digits are accepted. Six-digit RGB,
malformed text, and non-string colors are rejected. Invalid runtime writes leave
the previous value intact; invalid persisted properties fail validation.

For an existing bar widget configuration:

```cpp
#include "domain/ui_domain/models/widget_property.h"
#include "utilities/memory/memory_resource_manager.h"

using eerie_leap::domain::ui_domain::models::WidgetPropertyType;
using eerie_leap::utilities::memory::Mrm;

widget->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] =
    std::pmr::string("#33CC9980", Mrm::GetExtPmr());
widget->properties[WidgetPropertyType::COLOR_SECONDARY_ACTIVE] =
    std::pmr::string("#6688AA40", Mrm::GetExtPmr());
widget->properties[WidgetPropertyType::OPACITY] = 128;
```

The primary property colors the fill; secondary colors the background track.
Alpha 128 with widget opacity 128 gives approximately 25% coverage before
ancestor opacity and mask coverage. Colors replace theme RGBA, including alpha;
they do not multiply by theme alpha. Whole-widget opacity uses LVGL layered
composition, so overlapping parts fade together. Images and dial needles keep
their original colors and pixel alpha and inherit exactly one widget fade.
An image icon takes its width, height and colour format from the `.lvimg` header (see
[Image files](IMAGE_FILES.md)).

`OPACITY` defaults to 255 and accepts integers 0-255. Runtime bindings also
accept in-range unsigned integers, but not floats, booleans, or strings.
Transparent color alpha alone does **not** suspend tracking or rendering.

## Reset and theme fallback

An omitted color or an empty string selects the current theme/default. Explicit
transparent black (`#00000000`) is a color override, not a reset.

```cpp
widget->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] =
    std::pmr::string("", Mrm::GetExtPmr());
widget->properties.erase(WidgetPropertyType::COLOR_SECONDARY_ACTIVE);
widget->properties.erase(WidgetPropertyType::OPACITY);
```

Apply the updated configuration through the normal configuration path, or call
the live widget's `Configure(widget)` under the LVGL lock. Merely editing the
configuration map is not a live update. Omitting a previously supplied property
from a reapplied configuration restores its registered default.

Fallback is resolved from the current theme and never persisted. Each role and
state resolves independently: an unset inactive color does not inherit its
active override, and secondary/tertiary roles do not inherit primary. Custom
theme alpha is honored, for example:

```cpp
class TranslucentTheme : public DefaultTheme {
public:
    LvglColor GetSecondaryColor() const override {
        return LvglColor(0x345678, 96);
    }
};
```

Here `DefaultTheme` is from `views/themes/default_theme.h`, and `LvglColor` is
from `views/utilities/lvgl_color.h`. The theme and wrapper namespaces are
`eerie_leap::views::themes` and `eerie_leap::views::utilities`, respectively.

## Supported roles

`ACTIVE`/`INACTIVE` suffixes select visual states, never processing activity.
"Pair" below means both suffixes. Use `GetSupportedProperties()` to discover
the selected widget/icon's usable keys.

| Widget | Primary | Secondary | Tertiary | Selection/default |
| --- | --- | --- | --- | --- |
| Digital / setting / label icon | Active text | - | - | Theme primary |
| Horizontal chart | Active series | - | - | Theme primary, line and bar |
| Bar / filled arc | Active fill | Active track | - | Theme secondary fill; transparent track |
| Segmented arc | Stroke pair | - | - | Displayed on/off; secondary/transparent |
| Shapes (including oval) | Active fill or stroke | - | - | Theme accent |
| Slider | Filled-track pair | Background pair | Knob pair | Pressed/idle; primary/surface/accent |
| Toggle | Track pair | Knob pair | - | Checked/unchecked; primary/surface track, accent knob |
| Button | Background pair | Text pair | - | Pressed or checked/released; accent/surface background, primary text |
| Image / SVG / dial | None | None | None | Original image or document colours |

A label icon is its text alone, like the digital and setting indicators: no
background, radius or padding, sized to its text (the label's content size) and
centered in the icon's box. `COLOR_PRIMARY_ACTIVE` colors and fades the text
(theme primary by default). `COLOR_SECONDARY_ACTIVE` is not registered for it: a
stored value is accepted and ignored.

Basic and arc icon wrappers expose only their selected icon's properties. For
a button's explicit released and pressed (or checked) backgrounds:

```cpp
widget->properties[WidgetPropertyType::COLOR_PRIMARY_INACTIVE] =
    std::pmr::string("#6688AA80", Mrm::GetExtPmr());
widget->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] =
    std::pmr::string("#33CC99FF", Mrm::GetExtPmr());
```

The button synchronizes its child label's pressed and checked states, and draws
the active pair for either (a button is checked while its `VALUE` is not 0; see
[Controls that drive a sensor](#controls-that-drive-a-sensor)). The toggle's
inactive track remains underneath its checked indicator during transitions.

## Whole-widget animation

Every public widget supports the following properties, including basic/arc icon
wrappers, indicators, and controls. They affect the complete rendered widget,
not its layout rectangle or stored data.

| Property | Default | Accepted configuration value |
| --- | --- | --- |
| `ANIMATION_TYPE` | `0` (`None`) | Integer: `0` None, `1` Blinking, `2` Rotation |
| `IS_ANIMATION_ACTIVE` | `false` | Boolean requested enablement |
| `ANIMATION_DURATION_MS` | `1000` | Integer milliseconds per complete cycle, 2 through 2147483647 |

`Blinking` is a smooth eased fade: fully visible, transparent, then fully
visible within one duration. Odd durations give the extra millisecond to the
return half. `Rotation` turns clockwise once per duration at constant speed,
around the widget's anchor (`ANCHOR_POINT_X/Y`, centered by default. Both repeat indefinitely. Display refresh limits
visible timing; a 2 ms duration does not promise a 2 ms display update.

For an existing Dot or asymmetric icon configuration:

```cpp
#include "domain/ui_domain/models/animation.h"

using eerie_leap::domain::ui_domain::models::Animation;

widget->properties[WidgetPropertyType::ANIMATION_TYPE] =
    static_cast<int>(Animation::Type::Blinking);
widget->properties[WidgetPropertyType::IS_ANIMATION_ACTIVE] = true;
widget->properties[WidgetPropertyType::ANIMATION_DURATION_MS] = 1200;
```

For an existing dial configuration, configure the dial, not its needle:

```cpp
dial->properties[WidgetPropertyType::ANIMATION_TYPE] =
    static_cast<int>(Animation::Type::Rotation);
dial->properties[WidgetPropertyType::IS_ANIMATION_ACTIVE] = true;
dial->properties[WidgetPropertyType::ANIMATION_DURATION_MS] = 4000;
dial->properties[WidgetPropertyType::IS_SMOOTHED] = true;
```

The dial and its needle rotate together once; the needle's value rotation and
`IS_SMOOTHED` interpolation remain independent. The needle is a separately
configured child widget. It
may blink, but configuration checks reject a needle rotation animation because
the dial already drives its rotation. An image widget that is not a needle can
animate itself.
Apply configuration through the normal configuration path as described above.

Requested enablement is writable, **not** a running-state indicator. Type None
or active false leaves neutral presentation. Hidden, inactive, unready, or
zero-user-opacity widgets stop their generic effect but retain requested
settings. Restoring eligibility applies pending properties, including `VALUE`,
then restarts from full opacity/original orientation without hidden-time catch-up.
Changing type or duration also restarts; identical settings, data/color updates,
theme changes, and resizing preserve the current phase. Disabling animation
restores the presentation modifier, not the user's opacity or leaf transforms.

Animation fade multiplies `OPACITY` and existing RGBA alpha as a composed layer.
Its transparent midpoint does **not** hide or deactivate the widget: tracking,
dependent processing, focus, and input remain enabled. Use `IS_VISIBLE=false`
to hide and suspend input. Rotating controls use transformed hit testing;
external parent clipping still applies.

Animation properties use ordinary bindings and tracking rules: hidden widgets
retain the latest valid settings; explicit inactivity rejects incoming ordinary
settings. Type/duration bindings accept signed or in-range unsigned integers,
not floats, booleans, strings, or overflow. Active bindings accept booleans or
numeric exactly 0/1. Invalid input leaves the accepted setting unchanged.
Binding a logging signal to requested enablement requires an explicit binding;
existing logging visibility/default screens are not automatically migrated.

Only one generic effect runs per widget owner, alongside independent value
smoothing. Stacking widget effects, custom easing, direction, and phase
synchronization are not supported. Whole-layer rotation and
fade require temporary composition buffers; hardware capacity and frame rate
must be measured for the intended widget sizes and simultaneous effects.

## Navigation transitions

Navigation moves a whole screen group, not its individual widgets. Next and
Go To slide left, Previous and Back slide right (200 ms), including when
wrapping around. The current group stays still while the incoming one starts
three quarters of a display width away, completely transparent, and slides to
the center at full opacity. On a round panel (`CONFIG_GAUGE_ROUND_PANEL`,
including the 1.75-inch AMOLED) the moving content is clipped to a circle.
At rest the panel itself hides the corners.

Swipe up opens the configured overlay with the lowest screen ID. It slides up
the full display height (180 ms); swipe down closes it (160 ms). The stationary
modal scrim fades with it and only accepts dismissal taps that start after the
slide finishes.

After 8 pixels of movement a touch locks to its dominant direction. Screen groups
follow the finger one pixel for one pixel for up to 75% of the display width;
overlays travel up to the full height. Holding still pauses the transition;
dragging back reverses it. Release after a quarter of the display width or
height, or with a quick flick, to finish. Otherwise it slides back without changing
history. Only the remaining distance is animated. A drag that moves a group or
an overlay does not click the plain button it started on. A drag with nothing
to move, such as a sideways drag on the only group or a downward drag with no
overlay open, stays an ordinary press. Sliders, toggles and buttons that send a
press keep their own touch area.

Buttons and programmatic navigation still use the full timed transition.
Outgoing controls stop processing when a switch is committed. An overlay closed
midway through opening slides back from its current position. Startup,
configuration rebuilds and editor target changes are instant. Set
`CONFIG_EERIE_LEAP_UI_INSTANT_NAVIGATION=y` to skip navigation transitions
without changing widget animations or smoothing.

On the 1.75-inch AMOLED, `CONFIG_GAUGE_TRANSITION_CACHE` draws a screen once
and slides its pixels instead of redrawing the widgets and masking the corners
on each frame. Readings continue to arrive; the live view shows the latest
values when the slide ends. Overlay controls that fit inside the circle stay
live over a cached, dimmed background. Stacked and non-modal overlays, other
display formats and low-memory transitions use the ordinary LVGL rendering
path. See [S3 display memory](../esp32s3/MEMORY.md#s3-display-memory).

## Fonts

Text widgets draw with their theme's compiled font unless a TrueType font is
configured. Two properties select one:

| Id | Property | Value | Default |
| --- | --- | --- | --- |
| 49 | `FONT_FILE_PATH` | String: the name of a file in the `fonts` asset kind | Empty: the theme font |
| 50 | `FONT_SIZE_PX` | Integer em size in pixels, 8 through 256 | 20; `DigitalIndicator` 120 |

Label icon (`LabelIcon`), digital indicator, button, and setting indicator take
both. The size default applies when only `FONT_FILE_PATH` is set. `FONT_SIZE_PX`
without a file is accepted and ignored: a compiled theme font has its own size.
A missing file, a file that is not TrueType, or an out-of-range size leaves the
theme font in place (logged). Only `.ttf` is supported, through Tiny TTF; bitmap
(binfont) fonts are not.

### Built-in fonts

Three fonts are in the firmware's flash and need no upload. Name one in `FONT_FILE_PATH`:

| Name | Font | Use |
| --- | --- | --- |
| `Rubik-Medium.ttf` | Rubik Medium | The gauge's text face |
| `Montserrat-Medium.ttf` | Montserrat Medium | A wider, rounder face |
| `Inconsolata-Bold.ttf` | Inconsolata Bold | Monospace: readouts whose digits must not shift |

They are Latin-1 subsets (U+0020-007E and U+00A0-00FF, no hinting), with their kerning in a `kern` table (Tiny TTF
does not read the OpenType kerning that fonts usually carry; `make_fonts.py` next to the files converts it), so Latin text and the
accented letters of Western European languages draw, and everything else (Cyrillic, Greek, symbols, CJK) draws
LVGL's placeholder box; upload a font for those. They are SIL Open Font License 1.1 fonts (the licenses sit in
`app/src/views/assets/fonts/builtin/`).

The assets group serves them as files of the `fonts` kind, read-only: `assets ls fonts` lists them first with
`builtin: true`, and `READ` and `STAT` answer as for any file. `WRITE`, `DELETE` and `RENAME` of their names
are refused with the error `BUILT_IN` (16), so they can be neither replaced nor renamed nor deleted; a file
uploaded under a built-in's name (a name compares ignoring ASCII case) is hidden by the built-in. They count in
neither the volume's free nor its used bytes.

Tiny TTF reads a built-in from flash in place: no RAM copy, no read of the file system, whatever the number of
widgets and sizes. Each size still has the glyph cache described under Cost. They cost 139 KB of flash together
(Rubik 54 KB, Montserrat 69 KB, Inconsolata 16 KB); `CONFIG_EERIE_LEAP_UI_BUILTIN_FONTS=n` leaves them out, and a
unit built so lists no built-ins.

### Uploaded fonts

Upload the file (`assets put fonts NAME FILE`) under a flat name, `.ttf`, at most 256 KiB
(`EERIE_LEAP_UI_FONT_MAX_SIZE`), then set `FONT_FILE_PATH` to that name:

```sh
tools/smp_can_client.py <transport> assets put fonts Rubik-Subset.ttf ./Rubik-Subset.ttf
```

Subset the font before uploading, with fontTools `pyftsubset`, to ASCII or to
the glyphs the widget shows (for a readout, `0-9 . - +`). Rubik Medium is
208 KB whole; a subset is a small fraction of that. This cuts the RAM each
file takes, and
since fontTools rewrites every table, it also normalizes what reaches the
unit.

A font applies when the widget is built: when a configuration is applied or an
editor patch changes either property, which rebuilds the widget. It is not a
live binding. Uploading a new file under the same name reaches widgets built
afterwards; widgets already drawn keep the old one. A glyph missing from the
font draws LVGL's placeholder box; there is no fallback to a theme font.

### Cost

- The bytes of an uploaded file sit in external RAM, once per file, shared by all its sizes. A built-in font's
  bytes stay in flash and are read in place.
- Each file and size has one glyph cache in the LVGL heap, shared by every
  widget using it. It holds only glyphs that were drawn.
- Nothing is loaded per frame. A file is read when a widget is built, and a
  glyph is rasterized the first time it is drawn at a size; after that it is
  copied from the cache.
- An overlay is built when it opens and destroyed when it closes, so a font only
  an overlay uses is read and rasterized again at each opening.
- The cache holds at most `EERIE_LEAP_UI_FONT_GLYPH_CACHE_SIZE` (128 KiB) of
  glyphs per file and size, never fewer than 16 glyphs. If a font at one size
  shows more distinct glyphs on screen than that, glyphs are evicted and
  rasterized again on every frame. At 120 px the limit is 18 glyphs by default.

`transform_scale` does not size text: a scaled label renders whole into an
off-screen ARGB layer, and that layer is resampled on every redraw (memory,
CPU and blur). Use `FONT_SIZE_PX`.

## Live bindings

Color bindings publish RGBA text, including an empty string for reset. For
example, using the UI model and sensor event-bus types:

```cpp
#include "utilities/string/string_helpers.h"

using eerie_leap::utilities::string::StringHelpers;

widget->bindings.push_back(PropertyBinding {
    .target = WidgetPropertyType::COLOR_PRIMARY_ACTIVE,
    .event = {
        .channel = EventChannelId::Sensors,
        .event_type = std::to_underlying(SensorEventType::DataUpdated),
        .payload_key = std::to_underlying(SensorPayloadType::Value),
        .selector_key = std::to_underlying(SensorPayloadType::SensorId),
        .selector_value = std::pmr::string("color_demo", Mrm::GetExtPmr())
    }
});

SensorEventsChannel::GetInstance().Publish({
    .source_id = 0,
    .type = SensorEventType::DataUpdated,
    .payload = {
        { SensorPayloadType::SensorId, StringHelpers::GetHash("color_demo") },
        { SensorPayloadType::Value, std::string("#33CC9980") }
    }
});
```

Include `domain/ui_domain/models/property_binding.h`, `subsys/event_bus/event_channel_id.h`,
and `domain/sensor_domain/event_bus/sensor_events_channel.h`. `PropertyBinding`
belongs to `eerie_leap::domain::ui_domain::models` and carries rt_core's
`EventBinding` as `event`; `EventChannelId` belongs to
`eerie_leap::subsys::event_bus`, and the sensor types to
`eerie_leap::domain::sensor_domain::event_bus`. Initialize the application's
event channels before publishing. Register bindings before configuring/rendering;
only supported targets subscribe. Configured sensor-name selectors are hashed
by the binding dispatcher; publish the matching hash in `SensorId` as above.
A binding on the Sensors channel must select a sensor by `SensorId`, in any
direction: without a selector it would receive every sensor and make the unit
publish every reading, so the validator refuses it. A client's apply also checks
each binding's event type and payload keys (an outbound binding's under its
outbound event type) against the channels this unit registers. An integer
selector may be written in the uint32 range, as a hash is; it reads as the int32
with the same 32 bits, the same selector, and a re-save writes it that way.
Publish from services rather than accessing LVGL directly; widget dispatch takes
the LVGL lock before its dispatch guard.

### Controls that drive a sensor

A control publishes through its outbound bindings (`Out` or `InOut`): the binding's channel,
payload key and selector are the route, and `outbound_event_type` is the event. A slider or a
toggle publishes its `VALUE` when the user moves it, after storing it (`SetPropertyLocal()`). A
button holds no state and sends its press with `PublishPropertyLocal()`, the publishing half of
`SetPropertyLocal()`, which has no gates and no store write, so the release a suspension owes
still goes out.

- **Press.** A button with an outbound binding on `VALUE` publishes 1 when LVGL marks it pressed
  and 0 when it is released, loses the press, or has it ended by a suspension (hidden, inactive
  or zero opacity) or by its teardown, each change once, as a physical button's contact does.
  The values go out as floats, 1.0 and 0.0. The button never writes `VALUE` itself.
- **Shown value.** `VALUE` is what an inbound binding writes. The button is checked while it is
  not 0, drawn with the active pair a press uses, so one `InOut` binding presses with its
  outbound half and shows the reply with its inbound half, and a press that does not take leaves
  the button as it was. After a UI rebuild the replay brings the sensor's value back.
- **Touch area.** LVGL reports a press at touch-down, before it can tell a tap from a swipe, so
  a button with an outbound binding on `VALUE` captures its gestures as a slider does: no swipe
  starts on it, and a screen needs room beside it to swipe from. A button without one lets
  swipes through. A click runs the button's `NAVIGATION_INTENT` either way; a target without an
  intent navigates nowhere.

To drive a sensor, bind the control on the `Sensors` channel with `InputRequested` as the
outbound event, selecting a control sensor, `CONTROL_INDICATOR` or `CONTROL_ANALOG` (rt_core
`docs/sensors.md`, "Control sensors"). The sensor's pipeline asserts `DataUpdated`, the fact the
inbound half shows.

- A **button** drives a `CONTROL_INDICATOR`, and the sensor's conditioning decides what a press
  is: `Level` is 1 while the button is held, `Toggle` flips a switch the sensor keeps at each
  press, and `debounce_ms` makes a press count once it has held that long, so a tap does nothing
  and a hold acts. A toggle control drives a `Level` one the same way.
- A **slider** drives a `CONTROL_ANALOG` with its position, a number, on every drag tick. A
  sensor publishes no range, so the slider takes `MIN_VALUE`, `MAX_VALUE` and `STEP` from its
  own properties and sends nothing without one. `InOut` suits a sensor in the slider's units:
  the slider then shows the committed value once the finger lifts. A sensor whose expression
  maps the position to other units replies in those units, so bind its slider `Out` only.
- Any sensor can be shown: `VALUE` bound inbound from `Sensors` / `DataUpdated` / `Value` lights
  a button while an indicator is on, whether a GPIO, CAN, expression or control one. The GPIO
  `logging_button` can be shown on the screen, never flipped from it.

**Apply checks.** Every UI load refuses an outbound binding on the `Sensors` channel that
publishes anything but `InputRequested`, since only the pipeline asserts `DataUpdated`. A
client's UI apply also refuses a binding that publishes `InputRequested` for a sensor that is
not a control sensor (`CONTROL_INDICATOR` or `CONTROL_ANALOG`) in the sensors configuration the
unit runs, and a client's display apply refuses a `brightness_sensor_id` that does not name an
analog sensor. They run when the UI or the display configuration is applied. A later sensors
apply is not checked against them: a binding left without its control sensor stays inert, and a
brightness whose sensor it takes away keeps its last value until a manual change.

### Brightness that follows a sensor

The display configuration names the sensor the brightness follows, `brightness_sensor_id`, next
to the `brightness` it stores; empty means none. `DisplayService` subscribes to that sensor's
`DataUpdated` / `Value` and applies each value as it applies a request: clamped to 10 through
255, with `Changed` published on the Settings channel when the brightness moved, so a widget
bound to `display.brightness` shows it. The sensor's expression maps its units to the
brightness's, and a bias on an ambient light sensor is a sensor too: follow a `VIRTUAL_ANALOG`
such as `ambient_light * 2 + screen_dimmer`, where `screen_dimmer` is a slider's control analog.

The latest change wins, and only a manual one is saved. A manual change is a person setting the
brightness: a widget bound to `display.brightness` sends `ChangeRequested`, or a client writes
the display configuration. It applies at once and becomes the stored brightness, which the unit
starts with until the sensor's first value. The sensor's next value replaces the brightness on
the panel, never the stored one, so a sensor that changes all the time costs no flash write. If
the sensor goes away, the panel keeps the last followed value until a manual change.

Examples, written with the names of the numbers that a stored configuration holds:

```
# An on-screen logging button.
sensors:          { id: "screen_logging_button", type: CONTROL_INDICATOR, input_mode: Toggle }
logging control:  { triggers: [ { channel: Sensors, event_type: DataUpdated, payload_key: Value,
                                  selector_key: SensorId, selector_value: "screen_logging_button" } ] }
button:           properties: { LABEL: "LOG" }
                  bindings:   [ { target: VALUE, direction: InOut, event_type: DataUpdated,
                                  outbound_event_type: InputRequested, channel: Sensors, payload_key: Value,
                                  selector_key: SensorId, selector_value: "screen_logging_button" } ]

# A slider whose position is a sensor, and the brightness following it.
sensors:          { id: "screen_dimmer", type: CONTROL_ANALOG }
slider:           properties: { MIN_VALUE: 10, MAX_VALUE: 255, STEP: 5 }
                  bindings:   [ { target: VALUE, direction: InOut, event_type: DataUpdated,
                                  outbound_event_type: InputRequested, channel: Sensors, payload_key: Value,
                                  selector_key: SensorId, selector_value: "screen_dimmer" } ]
display:          { brightness: 160, brightness_sensor_id: "screen_dimmer", ... }
```

Each press flips the logging switch, the trigger starts or stops logging, and the button is lit
while the switch is on. The sensor alone changes that: with `debounce_ms: 1000` the button has
to be held a second to start or stop logging, and with `input_mode: Level` the sensor is on only
while the button is held, so logging runs only then. With `direction: Out` the button drives the
switch without showing it. `NAVIGATION_INTENT: CloseOverlay` on the same button also closes the
overlay it sits on.

Dragging the slider sets `screen_dimmer`, and the brightness follows it without a write to
flash; the stored 160 is what the unit starts with until the slider first moves. Either sensor is
a sensor like any other: widgets bound to it show it, a CAN message with a signal named after it
sends it, and BLE live data and expressions read it.

### Binding a widget's box

A root widget's position and size can be bound too, by four properties in the
cells of its screen's grid, like the record's `position` and `size` (y counts up
from the bottom, and a pixel grid's cell is a pixel):

| Id | Property | Default |
| --- | --- | --- |
| 45 | `LAYOUT_X` | the record's `position` x |
| 46 | `LAYOUT_Y` | the record's `position` y |
| 47 | `LAYOUT_WIDTH` | the record's `size` width |
| 48 | `LAYOUT_HEIGHT` | the record's `size` height |

A change moves or sizes the widget's LVGL object in place, with no rebuild (an
inbound value is truncated to an integer). A bound size under one cell is held
at one, and a size or a position is held to the grid. The record stays the one
place the box is written: the properties are binding targets only, and a
properties map that holds one is refused ("set by the widget's position and
size"). A child fills its owner's box, so a binding to one on a child is refused
("a child fills its owner"); the owner takes it. Like the other properties, a
change reaches a widget that is hidden or on an inactive group when it is shown
again.

## Activity and compatibility

All three management properties default to enabled/full coverage:
`IS_ACTIVE=true`, `IS_VISIBLE=true`, `OPACITY=255`.

| Condition on widget/owner | Incoming ordinary properties | Visual work and local input |
| --- | --- | --- |
| Explicit `IS_ACTIVE=false` | Rejected before storage | Suspended, current appearance retained |
| Hidden widget, ancestor, screen, or group | Latest valid value retained per property | Suspended |
| Widget/owner `OPACITY=0` | Latest valid value retained per property | Suspended |
| Active, effectively visible, positive opacity | Accepted and applied | Enabled once rendered |

`IS_ACTIVE`, `IS_VISIBLE`, and `OPACITY` bindings remain eligible under every
condition so suspended widgets can be restored. Activity/visibility bindings
accept booleans or numeric 0/1; direct configuration/store values require booleans.
Restoration waits for **all** rendering gates to open, then applies retained
properties without another source event. Hidden updates coalesce: a chart
appends only the latest pending sample. Switching away and back without a new
sample leaves the chart history unchanged. Updates rejected during explicit
inactivity are never replayed. Inactive controls cannot publish, navigate, or change
values; the one exception is a button's release, which a suspension that cuts a
press short still sends.

`IS_SMOOTHED` eases between values an indicator shows one after another. The
first value after the widget is built, the first a `VALUE` binding delivers (the
record's value is no reading) and the first after a suspension are shown at
once; an easing a suspension cut short completes on restoration. After
an explicit `IS_ACTIVE=false`, whose events are dropped, the first event is also
shown at once. Bars and filled arcs position their fill on a 0..10000 scale over
the range, so they move in sub-unit steps.

Horizontal line and bar charts append each reading immediately. With
`IS_SMOOTHED`, the [scroll controller](../../src/views/widgets/indicators/horizontal_chart_indicator/chart_scroll_controller.h)
moves the plot by elapsed time and gradually adjusts its speed to the sample
rate. Two older points sit outside the viewport on the left, so an early
arrival can carry the unfinished motion into the next step without queueing
new readings. `CHART_POINT_COUNT` still controls the visible history. The
plot stops at the latest reading if data runs out. A gap over 10 s, the first
value and the first after a suspension do not scroll. Without `IS_SMOOTHED`
the chart jumps a point per value.

Line charts draw a 6 px antialiased stroke through the readings. A monotone
cubic joins adjacent samples without overshooting a peak or dipping below a
trough. The range limits sit 3 px inside the plot so the whole stroke fits.
`IS_SMOOTHED` controls scrolling only. The first draw after a sample or resize
rasterizes the curve directly into an alpha mask, including the hidden history.
Scrolling and recoloring reuse it. If the mask cannot be built, the chart logs
a warning and draws LVGL's line segments instead.

The chart owns the history and maps it to plot coordinates. The reusable
[stroke mask](../../src/views/rendering/stroke_mask.h) takes local points and
a stroke width, caches the covered rows as A8 in external memory, and applies
color at draw time. Use a polyline for arbitrary line segments, or the
[monotone spline](../../src/views/rendering/monotone_spline.h) for points with
strictly increasing, not necessarily equally spaced, x coordinates. The
spline emits chords directly to the renderer without allocating a second path.

Persisted IDs 0-33 and CBOR version 1/layout are unchanged. Opacity is ID 34;
the six colors are IDs 35-40; animation type, requested active, and duration are
IDs 41-43; `FONT_FILE_PATH` and `FONT_SIZE_PX` are IDs 49 and 50. Old
configurations load without enabling animations. Older firmware rejects these
new IDs; this is not downgrade compatibility. Color
membership/cache indexing uses an explicit list, not consecutive enum IDs.

Migrate old icon configurations that used `IS_ACTIVE=false` to hide:

```cpp
widget->properties.erase(WidgetPropertyType::IS_ACTIVE);
widget->properties[WidgetPropertyType::IS_VISIBLE] = false;
```

Retarget their show/hide bindings to `IS_VISIBLE` too. The built-in logging dot
already follows this rule and stays static. If inactivity formerly selected a
label's alternate palette, use explicit normal-appearance color overrides
instead. Do not reinterpret every persisted false activity flag as invisibility:
it now means paused tracking and processing, not a palette or visibility state.

## Native simulator gallery

These are real LVGL snapshots from `widget_colors.test_simulator_gallery` in
[widget_colors.cpp](../../../tests/functional/views/src/widget_colors.cpp),
enlarged 2x with nearest-neighbor sampling. The deterministic buffer-only native
simulator gallery does not replace the application's screens or persist any
configuration. Captions are added outside LVGL. The solid empty frames are
intentional hidden/zero-opacity cases, not missing assets.

![Theme, explicit RGBA, and whole-widget opacity](images/widget_colors_rgba.png)

Read left to right: default, dark, monochrome; translucent theme secondary
`#34567860`, explicit fill `#33CC9980` plus track `#6688AA40`, then the same
explicit colors with whole-widget opacity 128. Each bar's value is 70.

![Idle and active native control states](images/widget_colors_states.png)

Columns are button, slider, and toggle. Top: released/idle/unchecked.
Bottom: pressed/pressed/checked. Activity remains true throughout.

![Retained hidden updates versus explicitly rejected updates](images/widget_colors_tracking.png)

Read left to right: value 25; hidden while values 50 and 80 arrive; revealed at
80. Then opacity zero while 60 arrives; restored at 60; activity disabled while
95 arrives and re-enabled, still showing 60. Assertions verify both the stale
display while suspended and the final value. Pixel checks require visible cases
to render content and hidden/transparent cases to render only the background.

### Regenerate

From the repository root in the development container:

```sh
mkdir -p twister-out-step7-previews
WIDGET_COLOR_PREVIEW_DIR="$PWD/twister-out-step7-previews" \
  west twister -c --disable-warnings-as-errors -j 4 -p native_sim \
  -O ./twister-out-step7-gallery -T ./tests/functional/views \
  -- -flash_in_ram '-test=widget_colors::test_simulator_gallery'
```

The test writes 18 numbered PPM files only when the environment variable is set.
Without it, the assertions still run on every supported test platform. Use a
normal Twister run as above: `--test-only` can skip an already-passing scenario.
The harness handles the native runner's post-report shutdown.

Assemble the documentation images with the container's Pillow installation:

```sh
python - <<'PY'
from pathlib import Path
from PIL import Image, ImageDraw

source = Path("twister-out-step7-previews")
frames = sorted(source.glob("*.ppm"))
assert len(frames) == 18
groups = {
    "rgba": ([0, 1, 2, 3, 4, 5], ["Default", "Dark", "Monochrome", "Theme alpha 96", "Explicit RGBA", "Widget opacity 128"]),
    "states": ([6, 8, 10, 7, 9, 11], ["Button released", "Slider idle", "Toggle unchecked", "Button pressed", "Slider pressed", "Toggle checked"]),
    "tracking": ([12, 13, 14, 15, 16, 17], ["Initial: 25", "Hidden: accepts 80", "Revealed: 80", "Opacity 0: accepts 60", "Restored: 60", "Inactive: rejects 95"]),
}
for name, (indices, captions) in groups.items():
    sheet = Image.new("RGB", (624, 352), "#f4f5f6")
    draw = ImageDraw.Draw(sheet)
    for position, (index, caption) in enumerate(zip(indices, captions)):
        left, top = (position % 3) * 208 + 8, (position // 3) * 176 + 8
        with Image.open(frames[index]) as image:
            assert image.size == (96, 72)
            sheet.paste(image.resize((192, 144), Image.Resampling.NEAREST), (left, top))
        draw.text((left, top + 150), caption, fill="#202428")
    sheet.save(f"app/docs/ui/images/widget_colors_{name}.png")
PY
```

The interactive application remains available with `scripts/build.sh native`
and `west build -d build/native -t run` on an SDL-capable display. Its sample configuration is
independent of the deterministic gallery above.
