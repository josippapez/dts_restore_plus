# Dolby Atmos reporting — firmware investigation

A December 2026 investigation by shark300 (#93), kept as a snapshot: it is not
updated with later firmware or code changes. What the code does now is in
[PASSTHROUGH.md](PASSTHROUGH.md#truehd-atmos-notification).

## Background and scope

This document investigates Dolby Atmos notification reporting for TrueHD
passthrough and the native metadata reporting paths in LG firmware.

The December 2026 investigation covers 15 LG OLED firmware releases
across nine models (C9, CX, C1–C6 and G2) and eight webOS generations,
from webOS 4.5 to 26. Firmware findings are based on static binary analysis;
notification metadata alone does not establish lossless transport or
object rendering. Historical playback observations are identified separately.
The diagrams summarize the previously recorded disassembly findings, not a
complete runtime trace.

## History

### 2026-08-19 — The "Dolby Atmos" / "DTS:X" badge (C5)

Investigated on the C5, because it is the question users actually
ask: *E-AC-3 content shows an Atmos badge and DTS/TrueHD content does not — can that
be fixed?*

In the August C5 playback observation, the badge appeared with **TV speakers only**
and no AVR attached. This observation does not establish object rendering.

The earlier investigation focused on **`libgstlgaudiodec.so`**, LG's
GStreamer audio decoder element, which contains an Atmos codepath:
`LGADEC_CODEC_EAC3_ATMOS`, `LGADEC_CODEC_AC4_ATMOS`, `INPUT_STREAM_ATMOS` /
`INPUT_STREAM_NON_ATMOS`, `atmos_decoding`, `isAtmos`, `lgadec_get_atmos`. Its sink
caps are:

```
audio/x-ac3  x-ac4  x-adpcm  x-alaw  x-eac3  x-flac  x-iamf  x-lpcm  x-lpcm-1
x-mulaw  x-opus  x-private-lg-lpcm  x-private-ts-lpcm  x-private1-ac3
x-private1-lpcm  x-private2-lpcm  x-raw  x-vorbis  x-wma
```

**No `audio/x-dts`. No `audio/x-true-hd`.** Only E-AC-3 and AC-4 have Atmos enums at
all in this element. DTS and TrueHD are absent from its advertised sink caps;
this limits that decoder path, not the entire LG audio stack or the separate
sink-caps reporting path.

**Original conclusion (C5, August 2026):** the Atmos/DTS:X badge was considered
unavailable based on the GStreamer decoder's caps. This conclusion is historical,
not a general limitation of notification reporting: the native element decoder
and sink-caps findings below identify additional Atmos metadata paths.

### TrueHD Atmos label correction

TrueHD Atmos passthrough with `immersive=none` and a missing native Dolby Atmos notification was reported
([#62](https://github.com/josippapez/dts_restore_plus/issues/62)).
The earlier fix ([#63](https://github.com/josippapez/dts_restore_plus/pull/63))
corrected the audio-service label by polling after track selection.

### 2026-12 — Firmware investigation

On C4 (43.21.96, webOS 26), duplicate Dolby notifications were observed.
On initial playback, a Dolby Vision-only notification could appear,
followed approximately two seconds later by a combined Dolby Vision and
Dolby Atmos notification ([#90](https://github.com/josippapez/dts_restore_plus/issues/90)).
These observations prompted an investigation of LG's native reporting path.

The C4/C5/C6 investigation identified a separate Atmos reporting path in
the audio sink and native element decoder, superseding the August
conclusion. The subsequent firmware comparison established that all five
HD passthrough allowlisted sink builds report `immersive=ATMOS` when
the `atmos` caps field contains a readable boolean, irrespective of its
value. The `atmos` field the MAT carrier now sends (see
[Scope of the implementation investigation](#scope-of-the-implementation-investigation))
rests on this finding.

The wider investigation also identified a separate native element
decoder-to-sink metadata path, including on CX and C1. Unlike the
GStreamer caps path, that path tests the value of the JSON `bAtmos`
boolean. The traced metadata stages are documented separately below; the older firmware findings do not extend the HD passthrough allowlist.

The GStreamer reporting investigation identified the same application
message format in all examined decoder and later sink builds. The bus
callback, player-factory application-message dispatch and audio-info
callback were traced across all 11 distinct player-factory builds.
The comparison also covered audio-info handling in all 12 distinct
Starfish builds.

The C9 trace identifies both UMS subscriptions and their Luna calls.
The webOS 5–26 trace reaches the UMS send entry point in all nine
connector builds. Internal transport and runtime delivery remain unverified.

The following sections describe the caps contract, its firmware coverage,
and the native notification machinery.

## Caps contract

LG's webOS 24–26 sink reports Atmos whenever the `atmos` caps field is
present, whatever its value. The contract, with the sink's branch, is in
[PASSTHROUGH.md](PASSTHROUGH.md#caps-contract).

## Firmware compatibility

| webOS | Firmware releases | Atmos caps handling in the examined GStreamer sink path | Native element sink `bAtmos` handling | Dolby popup timer | HD allowlist matches |
|---|---:|---|---|---|---:|
| 4.5 | 1 | Field name not present | Not present in examined filesystems | 700 / 1300 ms (`tvservice`) | 0 |
| 5–6 | 2 | Field name not present | Boolean value | 1300 ms | 0 |
| 22–23 | 2 | Boolean retained; no `immersive` assignment | Boolean value | 2000 ms | 0 |
| 24–26 | 10 | Successful boolean read sets `immersive=ATMOS` | Boolean value | 2000 ms | 7 |
| **Total** | **15** | | | | **7** |

### Earlier sink implementations

On C2 (04.40.93, webOS 22) and C3 (13.40.76, webOS 23),
`gst_lg_audio_render_event()` reads the boolean into the internal audio
information, defaulting to false when the field cannot be read. The
`gst_structure_set()` calls assigning `immersive=ATMOS` or
`immersive=none` are not present in that path. Both firmware releases
already contain the Dolby notification machinery described below;
its presence does not imply support for Atmos reporting through MAT
carrier caps. In both builds, `lgao_push_first_event()` references the
stored `atmos` value when assembling an internal audio event. The event
also contains fields such as `acmod`, `clock-x4`, `au-length` and
`sample-number`.

On C9 (webOS 4.5), CX (webOS 5) and C1 (webOS 6), the examined
`libgstlxaudiosink.so` binaries do not contain the `atmos` caps field
name. CX and C1 nevertheless have the separate native element metadata
path and Dolby notification machinery described below. The C9 firmware's eight SquashFS partition listings contain neither
`libelement-audio-decoder` nor `libelement-audio-sink`, and no
`libav-proxy` or `libav-connector` filenames.

### HD passthrough allowlist

[`w25_pt_sink_verified()`](../restore/init_dts25.sh) checks the SHA-256 of
`libgstlgaudiosink.so` before the boot script creates
`/run/dts25/sink-ok`. `verified_sink()` in
[`lgroute.c`](../restore/src/lgroute.c) requires that marker and the expected
sink plugin, factory and `pcm-multi-ch` property.

The seven matching firmware releases contain all five distinct allowlisted
sink binaries, including the G2 (33.22.95) build. The three other releases
with the same caps contract (C2/C4 on webOS 24 and C6 on webOS 26) are not
allowlisted. See [Firmware evidence](#firmware-evidence) for binary identities.

All five allowlisted sink builds have the same examined caps-to-immersive assignment. A hash match establishes sink identity, not the remaining installation or runtime requirements.

## GStreamer Atmos reporting

The diagram shows how webOS 5–26 carries playback metadata to the
audio-service request. Each arrow summarizes a stage that can depend on
the selected player and its state. The C9 path is shown separately.

```mermaid
flowchart TD
    LX["webOS 5–6 LX decoder"] --> MSG["media-info application message"]
    LG["webOS 22–23 LG decoder"] --> MSG
    SINK["webOS 24–26 LG sink caps"] --> MSG
    MSG --> BUS["GstBus message callback"]
    BUS --> PF["Player factory filters and track lookup"]
    PF --> EV["Audio-info callback, event 7"]
    EV --> SF["Starfish immersive conversion"]
    SF --> AV["AVProxy and queued AVConnector dispatch"]
    AV -->|Dispatch permitted| SEND["UMSConnector.sendMessage"]
    SEND -.-> API["Audio service tv/setQualityAttribute"]
```

The dashed arrow marks the boundary between the send call and delivery
to the service.

### C9 GStreamer and ACB reporting

On C9 (05.50.00, webOS 4.5), the LX decoder in
`/usr/lib/gstreamer-1.0/libgstlxaudiodec.so` implements
`_gst_lx_adec_send_media_info()`. It calls `lxadec_get_atmos()`,
normalizes the returned status to 0/1, compares it with its previous
`isAtmos` state (confirmed by DWARF), and reports changes
as `immersive=ATMOS` or `immersive=none` in a `media-info` application
message with `stream-id`. Other audio fields can also trigger a message.

In `liblxa.so.2.0.0`, `lxadec_get_atmos()` queries
`KADP_AUDIO_GetDecoderInfo()`. It selects the reported Atmos byte
only for the internal values 2 or 3 in the decoder context
and when `KADP_AUDIO_IsAtmosDecodingAvailable()` returns zero;
otherwise it reports zero on the successful decoder-info path.
The meaning of those internal values and the KADP implementation
are not established by this trace. This is not evidence that the
decoder can detect Atmos in TrueHD or MAT passthrough.

The examined C9 `libgstlxaudiosink.so` contains none of the standalone
strings `atmos`, `immersive`, `bAtmos` or `media-info`.

The C9 player factory's `Pipeline::handleBusApplication()` recognizes
`media-info`, resolves the audio track index from `stream-id` and
calls `Pipeline::handleAudioInfo()` when `dual-mono` or `immersive`
is present. The latter copies a nonempty immersive string into the
audio-info JSON and dispatches callback event 7.

In the C9 `/usr/sbin/starfish-media-pipeline` executable, both
`CreateConnection()` (via `preCreatePlayer()`) and the player-creation
path in `LoadCommon()` pass `StarfishMediaPipe::callbackFunction()`
to `smp::MediaApiPrivate::createPlayer()`. This saves the callback
and registers the Starfish API callback thunk with the player.
The vtable slot resolves to `AbstractPlayer::registerEventCallback()`,
which calls `Pipeline::registerEventCallback()` and stores the
callback and context used for event 7 in `handleAudioInfo()`.

The registered thunk calls `StarfishMediaAPIs::callbackFunctionHook()`.
For event 7, the hook calls `handleAudioInfoEvent()` for a present
payload; that handler processes `track` and `dualMono` without
converting `immersive`. The event then reaches
`smp::MediaApiPrivate::sendCallbackEvent()`, which invokes the saved
`StarfishMediaPipe::callbackFunction()`. Its event-7 branch parses
the JSON and calls `sendEventToUMS("audioInfo", ...)`.
The later `generateAudioDecodeInfo()` and `avcConnectedCallback()`
symbols are absent from the examined C9 Starfish executable.
The corresponding event-7 sender also exists in
`libplayerAPIs.so.1.0.0`.

#### C9 UMS subscription and forwarding

The C9 firmware implements two subscription stages:

1. **Per-pipeline subscription.** In `libpipeline.so.1.0.0`,
   `Pipeline::readyEvent()` subscribes to
   `com.webos.pipeline.<mediaId>/stateChange` with an empty JSON object
   and the callback `Pipeline::pipelineProcessStateEvent()`.
   The Starfish executable registers the `stateChange` method with
   `PropertyChangeSubscriptionEvent()`, which adds the subscriber
   using an empty subscription key.
2. **Client subscription.** In `libumedia_api.so.1.0.0`,
   `uMediaClient::subscribe()` subscribes to
   `com.webos.media/subscribe` with a JSON `mediaId`.
   In `umediaserver`, the `subscribe` handler dispatches to
   `stateChangeCommand()`, which adds the subscriber using the
   requested media ID as the key. On the applicable resource
   connection path it calls `PipelineManager::stateChange(id, true)`;
   the manager looks up the pipeline and calls `Pipeline::stateChange()`
   to set its forwarding flag.

When event 7 is emitted, `StarfishMediaPipe::sendEventToUMS()`
adds `mediaId` inside the `audioInfo` object and serializes the
event. `sendJsonStringToUMS()` calls
`UMSConnector::sendChangeNotificationJsonString(payload, "")`.
The empty key selects the service name in the connector implementation,
matching the per-pipeline subscription registration.

The media server's `Pipeline::pipelineProcessStateEvent()`
retrieves the message text, calls `updateState()`, and, when
forwarding is enabled and the connector exists, sends the original
JSON text through `sendChangeNotificationJsonString()` using the
pipeline's media ID as the key. This is the same ID field used to
construct the per-pipeline service name.

In the examined `libums_connector.so.1.0.0` and
`libums_connector_impl.so.1.0.0`, the subscription implementation
registers the callback and calls `LSCall()`;
`SubscriptionHandlerProxy()` dispatches through
`EventHandler::handleEvent()` to the registered callback.
Subscriber registration uses `LSSubscriptionAdd()`, and
notification sending uses `LSSubscriptionReply()`. These mechanisms
are used at both subscription stages.

The client subscription callback resolves to
`uMediaClient::stateChange()`, which parses the string
`audioInfo.immersive`, substitutes `none` when the string is
empty, and invokes the virtual audio-info callback through the vtable. The browser plugin's `MediaClient` derives from `uMediaClient`;
its vtable relocation for the same slot resolves to
`MediaClient::onAudioInfo()`.

#### C9 browser and ACB forwarding

The browser media plugin provides an ACB reporting entry point.
`MediaClient::onAudioInfo()` conditionally dispatches to
`PlayerBase::handleAudioInfo()`, as confirmed by the PlayerBase and
derived-class vtables. The latter compares the immersive value with
`none` and returns early for that value. For other values it constructs
JSON with a context identifier and an audio object:

```json
{
  "context": "<context identifier>",
  "audio": {
    "immersive": "<immersive value>"
  }
}
```

`PlayerBase::setAcbAudioInfo()` calls `Acb::setMediaAudioData()`.
The HbbTV plugin also calls this method. In libAcb, the method calls
`ACB::AcbCore::setMediaAudioData()`, which parses the input, adds
`appId`, `pipelineId` and the `audioInfo` object to the request,
and calls `LSClient::callAsync()` using
`luna://com.webos.service.acb/setAudioInfo`. The service prefix is
resolved through `ACB_SERVICE_URI_`; `callAsync()` calls
`LSCallOneReply()`.

In AcbService, `setAudioInfo()` parses the request and binds
`setAudioInfoMsgHandler()` to a task. The handler obtains a
`SetAITask` through the ACB object's task-creation interface and
submits it to the task manager. The task dispatch in
`TaskMgr::doNextTask()` calls `doAudioInfoTask()`.
That function updates the ACB clone's audio information and
conditionally dispatches an action through `TaskMgr::doAction()`.
The action dispatcher can call `RendererMgr::setAudioInfo()`;
the latter obtains the audio-info parameter from the clone,
rejects an empty parameter, and calls `LSClient::callAsync()` with
`luna://com.webos.service.tv.sound/setMediaAudioData`.
`RendererMgr::retryAudioInfo()` also uses that endpoint.

The two subscriptions use different keys. The pipeline sends its event
to the media server, which can forward it to clients for that media ID.

```mermaid
flowchart TD
    LX["LX decoder"] --> PF["Player factory, event 7"]
    PF --> SF["Starfish audioInfo"]
    SF -->|stateChange| UMS["Media server"]
    UMS -->|Forwarding enabled| CLIENT["MediaClient.onAudioInfo"]
    CLIENT --> PLAYER["PlayerBase.handleAudioInfo"]
    PLAYER -->|Immersive value other than none| ACB["Acb.setMediaAudioData"]
    HBB["HbbTV plugin"] --> ACB
    ACB --> TASK["AcbService audio task"]
    TASK -->|Renderer action| TV["tvservice setMediaAudioData"]
    TV --> OBS["Media audio observer"]
    OBS --> TIMER["700 ms audio timer"]
    TIMER --> CHECK["Atmos check and popup policy"]
```

The callback registration, two UMS subscription stages, conditional
media-server forwarding and browser virtual callback are established
by the static call targets, vtable relocations and service/key
construction. The ACB-to-tvservice request path is likewise identified
by its call targets and service endpoints. Actual Luna bus delivery,
the runtime pipeline selection and notification behavior have not been
tested. No TrueHD/MAT passthrough support is inferred from these findings.

### Metadata producers and consumers

The following comparison covers all 15 examined firmware releases.
The decoder comparison covers every distinct GStreamer decoder build.
The producer column describes the identified immersive reporting mechanism.
The consumer and notification columns summarize component-level findings,
rather than an end-to-end playback trace for each release.

| webOS | GStreamer Atmos metadata producer / sink behavior | Player-factory and Starfish findings | Notification implementation |
|---|---|---|---|
| 4.5 (C9) | LX decoder: `lxadec_get_atmos()` and `media-info` | Media-info handling, event 7, two UMS subscription stages, UMS client / ACB reporting | `tvservice` |
| 5 (CX) | LX decoder: `lxadec_get_atmos()` and `media-info` | Media-info handling and immersive conversion | `TV` / `soundSettings` |
| 6 (C1) | LX decoder: `lxadec_get_atmos()` and `media-info` | Media-info handling and immersive conversion | `TV` / `soundSettings` |
| 22–23 | LG decoder: `media-info` with `immersive`; sink forwards the `atmos` boolean in an internal audio event | Media-info handling and immersive conversion | `DolbyManager` |
| 24–26 | LG sink: readable `atmos` caps boolean assigns `immersive=ATMOS` | Media-info handling and immersive conversion | `DolbyManager` |

Across webOS 4.5–23, the decoder's `send_media_info()` function
references `media-info`, `stream-id`, `immersive`, `ATMOS` and `none`.
Across webOS 24–26, the decoder still constructs `media-info` with
`stream-id`, but the immersive assignments are in the sink's caps-event
path instead. This comparison covers all distinct decoder builds in
the firmware sample.

In all five distinct webOS 4.5–23 decoder builds, the
`send_media_info()` implementation calls `lxadec_get_atmos()`
(LX) or `lgadec_get_atmos()` (LG), constructs `media-info` and
posts the application message. On CX, the LX Atmos query uses the
KADP audio decoder API. The older decoder route does not establish
support for TrueHD MAT caps on these platforms.

### GStreamer bus dispatch

All eight distinct webOS 24–26 LG audio sink builds contain the
following operations in the caps-event path of
`gst_lg_audio_render_event()`:

1. Create a `media-info` structure with `gst_structure_new_empty()`.
2. Obtain the sink-pad stream ID using `gst_pad_get_stream_id()`
   and set the `stream-id` field when the ID is available.
3. Read the caps boolean and assign `immersive=ATMOS` or `none`
   according to the success of that read.
4. Construct the message with
   `gst_message_new_custom(GST_MESSAGE_APPLICATION, sink, info)`
   (type 16384 / 0x4000) and call `gst_element_post_message()`.

All 14 distinct GStreamer decoder builds also use message type 16384
and `gst_element_post_message()` in their media-info producer;
the later decoders do not make the immersive assignment in that
function.

Across all 11 distinct `libpf` builds (15 firmware releases),
`Pipeline::connectGstBusCallback()` obtains the pipeline bus,
calls `gst_bus_add_signal_watch()` and connects the `message` signal
through `g_signal_connect_data()`. The callback address resolves via
the ELF GOT relocation to `Pipeline::gstBusCallbackHandle()`.
That callback checks the message type and dispatches application
messages to the selected pipeline's `handleBusApplication()`
implementation. Virtual dispatch was verified for `Pipeline`,
`GenericPipeline` and `CustomPipeline` in every examined build.

### Conditional forwarding

In each examined build, `GenericPipeline::handleBusApplication()`
checks the message name `media-info`, gets the source object's name,
and calls `g_strrstr()` for `decproxy`. A matching source name
takes the drop path; a nonmatching source proceeds to the base
`Pipeline::handleBusApplication()`. The test is on the actual
message source, not on whether a decoder elsewhere in the pipeline
has that name.

In every `Pipeline::handleBusApplication()` build, the media-info
branch reads `stream-id` with `gst_structure_get_value()` and
`g_value_get_string()`, rejecting a null string. The presence of
`immersive` is sufficient to select the audio-info processing branch,
independently of the other recognized audio-info fields. It calls
`TrackInfo::getAudioTrackIndexByStreamId()` and passes the returned
track index and structure to `Pipeline::handleAudioInfo()`.

`handleAudioInfo()` constructs the audio-info property tree with
the track index, reads the immersive string when present, and
serializes the outgoing JSON using `generateJsonString()`. The
registered callback is invoked, if non-null, with event 7, zero
timestamp and the serialized JSON. These dispatch operations are
verified in all 11 distinct builds.

| webOS | Stream-ID lookup | GenericPipeline `decproxy` drop | Platform Atmos support gate |
|---|---|---|---|
| 4.5 | Present | Present | Absent |
| 5–26 | Present | Present | Present |

The webOS 5–26 `handleAudioInfo()` implementations test the
immersive string length and a one-byte platform-support state
identified by the `platformSupportDolbyATMOS` diagnostic.
A nonempty immersive string is retained when the platform flag
is set; an empty string or cleared flag selects `none`.
This branch is verified in all ten distinct webOS 5–26
player-factory builds. C9 does not have that gate in the examined
handler; its separate notification path is described above.

### Starfish immersive conversion and reset state

All 12 distinct Starfish binaries in the firmware sample were examined.
In every webOS 5–26 build, `handleAudioInfoEvent()` has conditional
update paths that call `generateAudioDecodeInfo()` and
`AVProxy::setDecodeInfo()`. The generator compares the incoming
immersive value with uppercase `ATMOS` and selects lowercase `atmos`
or `none` for the outgoing decode-info metadata.

| webOS | Generator selects `atmos` when | Reset flag lifecycle | Sound-mode-dependent cached metadata reset |
|---|---|---|---|
| 4.5 | — (separate ACB / tvservice path) | — | — |
| 5–6 | Input is `ATMOS` | Not present in this conversion path | ✗ |
| 22 | Input is `ATMOS` and reset flag is clear | Initialized true; cleared in AV connection callback | ✗ |
| 23–26 | Input is `ATMOS` and reset flag is clear | Initialized true; cleared in AV connection callback | ✓ |

In all nine distinct webOS 22–26 Starfish builds, the constructor
initializes the flag to true. `generateAudioDecodeInfo()` reads it
both to select the immersive value and to serialize the boolean
`reset` field of the outgoing decode-info property tree.
`avcConnectedCallback()` contains the flag-clear operation and a
conditional path that regenerates and forwards audio decode information.
The flag's original C++ member name is not recovered; `reset` is the
verified serialized field name. The downstream interpretation of
that field and the actual runtime ordering are not established.
In webOS 5–6, the conversion does not have this flag check, the generator
does not serialize this reset field, and the connection callback has no
direct call to the audio decode-info generator.

A separate condition exists in every examined webOS 23–26 build:
`handleAudioInfoEvent()` compares the cached `tv.model.soundModeType`
string with `Dolby Atmos`. `handleConfig()` and the optional
`option/tv.model.soundModeType` load-message field populate the same
string member. On the applicable handler branch, a nonmatching sound
mode causes the cached audio-info property tree's `immersive` value to
be set to `none`. This is distinct from the generator's reset-state
gate; it is not an unconditional test preceding every AVProxy send.
The corresponding sound-mode comparison is absent from the examined
webOS 5, 6 and 22 audio-info handlers.

The shared AVConnector path has additional dispatch conditions,
verified across all nine distinct connector builds; see
[AVConnector dispatch](#avconnector-dispatch) below.

The callback registration trace includes
`AbstractPlayer::registerCallbackFunction()` forwarding to
`Pipeline::registerCallbackFunction()`. These static findings
explain the reporting mechanism, but do not establish that every
playback configuration selects the same player or displays a toast.

### Firmware coverage

| Stage | Coverage of static findings |
|---|---|
| Caps-to-immersive assignment | All 10 examined webOS 24–26 releases, including all five allowlisted sink builds |
| GStreamer application messages | 14 decoder builds and all 8 webOS 24–26 sink builds |
| Player-factory media-info handling | All 15 releases, 11 distinct libpf builds |
| Starfish audio-info handling | All 15 releases, 12 distinct builds including the separate C9 path |
| AVProxy / AVConnector | 14 webOS 5–26 releases, 9 distinct builds per library |
| Dolby notification machinery | All 15 examined firmware releases |

In webOS 26, C2–C5 share the same libpf binary. C2/C3 share
one Starfish binary, while C4/C5 share another. C6 has distinct
builds of both components. The webOS 25 C4/C5 pair also shares
both components. The remaining examined webOS 22–26 builds
are distinct. Binary identities are listed below.

Shared message formats do not extend the HD passthrough allowlist.
The webOS 22–23 sinks retain the boolean internally but lack the later
caps-to-`immersive` assignment.

## Native element Atmos reporting

### Decoder metadata

A separate reporting path exists in
`/usr/lib/element/libelement-audio-decoder.so.1.0.0` in all 14 examined
webOS 5–26 decoder builds. No separate native element decoder was found
in the examined C9 filesystems.

`Element::DecoderAudio::_updateAtmosInfo()` derives the Atmos flag from
the numeric codec value; the webOS 5, 6 and 22 builds also require
an Atmos-capable sound-mode type. The function itself does not inspect Atmos payloads. The codec
names in the original C4/C5/C6 webOS 26 trace are resolved from the
initializers of `ParamCodec::codecTypeTable` and
`ParamCodec::codecTypeTableRevs` (string-to-enum and enum-to-string).

| Firmware codec name | Atmos flag (webOS 26 C4/C5/C6) |
|---|---|
| `ac3` | `false` |
| `eac3` | `false` |
| `eac3_atmos` | `true` |
| `ac4` | `false` |
| `ac4_atmos` | `true` |
| `mat` | `false` |
| `mat_atmos` | `true` |
| `truehd` | `false` |
| `truehd_atmos` | `true` |
| `dts_x_p1` | `false` |
| `dts_x_p2` | `false` |

Equivalent semantic pseudocode for the original webOS 26 C4/C5/C6
codec-only implementations (descriptive names, not recovered LG
source-level member or enum names):

```cpp
void DecoderAudio::_updateAtmosInfo() {
    bAtmos = codec == EAC3_ATMOS ||
             codec == AC4_ATMOS ||
             codec == MAT_ATMOS ||
             codec == TRUEHD_ATMOS;
}
```

All other codecs clear the flag in the codec-only implementations.
In all 14 distinct native element decoder builds, `_makeDecInfoJson()`
reads the same object member written by `_updateAtmosInfo()` and inserts
its value as the JSON boolean `bAtmos`. The function also contains the
selected and source codec reporting fields `codec` and `codecSrc`.

Disassembly of `_updateAtmosInfo()` in every distinct native element
decoder build establishes the following comparison:

| webOS | Examined models | Condition for setting the Atmos flag | Implementation |
|---|---|---|---|
| 5–6 | CX, C1 | Codec enum 18, 20, 22 or 24 and sound-mode type `Dolby Atmos` | Conditional checks |
| 22 | C2 | Same codec enum set and sound-mode type condition | Conditional checks |
| 23 | C3 | Codec enum 18, 20, 22 or 24 | Jump table |
| 24–25 | C2, C4, C5, G2 | Same codec enum set | Bitmask, identical function bytes |
| 26 | C2–C6 | Same codec enum set | Bitmask, identical function bytes |

In all three webOS 5, 6 and 22 decoder builds, the additional condition
is the configured model sound-mode type, not a second codec detection
flag. `ParamConfigs::parseJson()` reads `tv.model.soundModeType` from
the `tv.model` JSON object and converts the string using
`ParamConfigs::soundModeTable`. Its initializer defines the same mapping
in all three builds:

| Model sound-mode type | Enum value | `bAtmos` for an Atmos codec |
|---|---:|---|
| `LG Sound Engine` | 0 | `false` |
| `Dolby Atmos` | 1 | `true` |
| `DTS Virtual X` | 2 | `false` |
| `max` (sentinel) | 3 | Not accepted as a valid configuration value |

`DecoderAudio::_initHandle()` copies the compiled default value (1)
from the static initialization data. `DecoderAudio::setConfigs()`
updates the member on a successful sound-mode parse and logs it as
`mSoundMode`; a missing or unrecognized sound-mode value takes an error
path rather than replacing the stored value. `_updateAtmosInfo()`
clears `bAtmos` when this member is not 1, even for an Atmos codec enum,
and includes a warning path for a BSP `codecDecoded` value that should
be non-Atmos. The condition concerns model configuration, not the
user-selected sound preset. The actual configuration delivered on a
particular TV is not inferred from the compiled default.

The C3 webOS 23 jump table no longer checks that member. In the examined
webOS 24–26 builds, the bitmask `0x01540000` selects the same four enum
values. The webOS 24–25 and webOS 26 implementations differ in their
member offsets, not in this selection logic.

The codec table initializers in the webOS 22 C2 build also map 18, 20,
22 and 24 to `eac3_atmos`, `ac4_atmos`, `mat_atmos` and `truehd_atmos`,
respectively. The same numeric selection is verified in all 14 builds;
this comparison does not independently establish every build's complete
string-to-enum mapping.

The additional decoder condition is absent starting with the examined
webOS 23 build, one generation before the GStreamer sink begins
assigning `immersive` from caps on webOS 24. These are independent
changes in separate reporting paths. The model sound-mode type is also
checked in a separate Starfish cached-metadata branch on webOS 23–26,
as described in [Starfish immersive conversion and reset state](#starfish-immersive-conversion-and-reset-state).

The webOS 26 GStreamer decoder (`/usr/lib/gstreamer-1.0/libgstlgaudiodec.so`)
also exposes E-AC-3 and AC-4 Atmos reporting, including
`LGADEC_CODEC_AC4_ATMOS` and `lgadec_get_atmos`. The C4 build includes
`dts_audiodec` and DTS caps strings; neither is present in the examined
C5 or C6 builds. The native element decoder retains DTS:X codec names on
all three models, which alone do not establish DTS:X decoding or passthrough
support.

### Sink metadata

Disassembly of `/usr/lib/element/libelement-audio-sink.so.1.0.0`
confirms the same JSON boolean handling across all 14 available
firmware releases using this native element reporting path (eight distinct
binaries, webOS 5–26). The C9 audio-data observer implementation is
described separately in [Dolby notification machinery](#dolby-notification-machinery).

`ASinkCore::setAudioInfo()` processes the `audioInfo.bAtmos` field
through an internal helper on webOS 5, 6, 22 and 23, and directly
on webOS 24–26. The code checks the value written by
`pbnjson::JValue::asBool(bool&)`, not merely whether the field exists.

| JSON `bAtmos` | Internal immersive value |
|---|---|
| absent | `none` |
| boolean `false` | `none` |
| boolean `true` | `atmos` |

`AudioInfoAD::makeJson()` serializes immersive metadata for reporting.
This is distinct from the GStreamer caps contract above: false and true
are not interchangeable in the native element sink.

### Audio-service reporting

The following separate diagram summarizes the native element reporting
path in the examined webOS 5–26 firmware, distinct from the GStreamer
caps-event path. Decoder flag selection and JSON serialization,
sink boolean handling and forwarding, and proxy/connector dispatch
were compared across the distinct webOS 5–26 builds.

```mermaid
flowchart TD
    DEC["Native decoder bAtmos"] --> SINK["ASinkCore.setAudioInfo"]
    SINK --> JSON["AudioInfoAD.makeJson(false)"]
    JSON --> PROXY["AVProxy and AVConnector"]
    PROXY -->|Initialized| QUEUE["Queued decode information"]
    QUEUE -->|Audio connector selected| CACHE["Cache audio metadata"]
    CACHE -->|Eligible connection| SEND["LSCaller and UMSConnector"]
    CACHE -->|Disconnected| WAIT["Retain for connection update"]
    WAIT -.->|Eligible on reconnect| SEND
    SEND -.-> API["Audio service tv/setQualityAttribute"]
    API --> IMM["Immersive state in audiod"]
```

The dashed arrows indicate conditional resubmission and unverified
service delivery. Both reporting paths share the connector logic.

`ASinkCore::setAudioInfo()` calls `ASinkCore::updateMediaInfo(true)`
in all eight distinct native sink builds. `updateMediaInfo()` checks
that the AVProxy pointer is non-null before processing the update;
its boolean argument selects the audio (`true`) or video (`false`)
branch. On the audio branch it calls `AudioInfoAD::makeJson(false)`,
serializes the JSON with `pbnjson::JValue::stringify()`, and passes the
`audio` type string and serialized JSON to `AVProxy::setDecodeInfo()`.
The CX build uses an intermediate unnamed helper for the audio JSON
construction and serialization; the other builds call those functions
directly. The normal `makeJson(false)` branch serializes the stored
immersive string, whereas `makeJson(true)` explicitly emits `none`.

All nine distinct `libav-proxy` builds check that the AVConnector
pointer is non-null before calling `AVConnector::setDecodeInfo()`
with the same two string arguments. If the pointer is null, they log
`avConnector doesn't exist` and do not dispatch. The connector delegates to the string-argument
overload of `AVConnectorImplementor::setDecodeInfo()`. The queued
callback invokes the separate no-argument overload, which selects the
appropriate connector. The audio dispatch path reaches
`AudioConnector::setDecodeInformation()`, followed conditionally by
`LSCaller::invokeAsyncCall()` and `UMSConnector::sendMessage()`. The
quality-attribute URI is resolved via `Audiod::SET_QUALITY_ATTRIBUTE`
in all nine connector builds:
`luna://com.webos.service.audio/tv/setQualityAttribute`.
The underlying UMS transport implementation and successful delivery
are not inferred from this send entry point.

In all 12 examined webOS 22–26 `audiod` binaries, the Luna-facing
`QualityManager::setQualityAttribute()` overload calls the JSON overload,
which calls `ModuleManager::notifySetImmersiveMode()`. The module
manager notifies registered modules that implement the immersive-mode
handler. For `DolbyManager`, this dispatch resolves to
`DolbyManager::eventSetImmersiveMode()`, which directly calls
`DolbyManager::setImmersiveValue()`. Notification delivery remains
subject to module registration and popup policy.

In both webOS 5 (CX) and webOS 6 (C1), the corresponding direct call
chain is `TV::setQualityAttribute()` → `TV::setImmersiveValue()`
→ `TV::startDolbyAtmosVisionPopupTimer()`. WebOS 4.5 uses the separate
C9 audio-data observer path described below.

The proxy and connector were examined for all 14 firmware releases
from webOS 5 through 26 (nine distinct builds of each library).
The webOS 24 C2/C4 pair, webOS 25 C4/C5 pair, and webOS 26 C2–C5
group each have byte-identical proxy and connector binaries within
their respective group. G2 on webOS 25 and C6 on webOS 26 use distinct
builds. All examined connectors use the same quality-attribute URI.
This does not establish identical runtime behavior for every configuration.
The native sink archive contains all 14 firmware copies. The proxy and
connector archives do not contain separate webOS 26 C4/C5 proxy or
connector copies; those identities refer to the earlier firmware
evidence. All eight sink, nine proxy and nine connector identities
are represented in the examined binaries.

The additional webOS 24 C4, webOS 25 C4/C5 and webOS 26 C6 builds
also expose a C wrapper, `AVProxySetDecodeInfo()`, in
`libav-proxy-wrapper.so.1.0.0`. Its implementation constructs strings
and calls `AVProxy::setDecodeInfo()`. The wrapper is an additional
entry point, not a required stage of the native element path.

### AVConnector dispatch

The following conditions are established by comparing the nine distinct
`libav-connector.so.1.0.0` builds. The check is on the normal decode-info
update path, not a general statement about every audio-service caller.

- The string-argument `AVConnectorImplementor::setDecodeInfo()` checks
  `getStatus(1)`. If it is false, the function logs that the implementor
  is not initialized and returns 1008 before queuing the update.
- Otherwise it copies both input strings into a mutex-protected queue
  and schedules the no-argument `setDecodeInfo()` through a GLib main
  context. CX constructs the GLib timeout source directly; the other
  builds use `dispatchEvent()` with a zero timeout. The later call is
  therefore not an unconditional synchronous continuation.
- The no-argument overload consumes the queued strings and calls
  `checkJsonSchema()`. All nine implementations check for the top-level
  `context` key after JSON parsing; the result distinguishes connector
  selection branches. The dedicated audio branch looks up `audio` and
  the video branch looks up `video`. A missing connector or invalid
  input can prevent the dedicated audio dispatch. Some video branches
  also forward audio information; these are not mutually exclusive
  end-to-end routes. A separate `surface` content-type branch is also
  identified in the examined webOS 23–26 implementations. In the
  examined webOS 22–26 connector builds,
  the video-related path also checks occupancy of `SUB_SCALER` through
  `isOccupiedResource()` and can log `Delay connection` instead of
  advancing the connection. This is a separate resource/connection
  condition, not a direct Atmos codec check.
- `AudioConnector::setDecodeInformation()` stores the decode-info string
  by content type before checking the connection state. A zero state
  logs `not send` and returns without an immediate service request.
  All nine builds also contain `_connect()` paths which look up cached
  audio information and call `updateDecodeInformation()`. Thus withholding
  an immediate send does not imply that the metadata is discarded.

Additional conditions in the audio connector differ by generation:

| webOS | Immediate send prerequisites beyond initialization and connector selection |
|---|---|
| 5–6, 22–23 | Nonzero audio connection state |
| 24 | Nonzero connection state; skip when audio-only is true, multiview mode is neither empty nor `none`, and an additional constructor-supplied boolean is true |
| 25 | webOS 24 conditions; valid JSON parsing; skip sink type 64 (`sub_sound` / `mixing_sound`) |
| 26 | webOS 25 conditions; skip sink type 128 (`sub_sound` / `mixing_sound`) instead |

The additional boolean has not been assigned a recovered source-level
name. The other two operands of the multiview condition are confirmed
by the member writes in `AudioConnector::setIsAudioOnly()` and
`AudioConnector::setMultiviewMode()` in every webOS 24–26 connector
build. The sink-type enum meanings are confirmed by the
`convertSinkType()` mappings in the webOS 25 and 26 builds; the numeric
change is not a change in the named sink types excluded. Both the
multiview and sink-type suppression branches log the diagnostic
`setQualityAttribue skipped` (original spelling). The webOS 25–26
implementations parse the input JSON and access `pipelineInfo`; a failed
parse returns before the normal metadata update and send path.

Where dispatch is permitted, `LSCaller::invokeAsyncCall()` calls
`UMSConnector::sendMessage()`, with or without a response callback.
This call is present in all nine implementations. The investigation
establishes the dispatch decisions in these functions, not the runtime
configuration of every player, the eventual service delivery or the
exact scheduling of all reconnection and notification callbacks.

The examined webOS 22–23 firmware contains the native element immersive
metadata handling described above, independently of the later GStreamer
sink caps assignment. This does not establish whether supplying GStreamer
MAT caps activates the native element reporting path.

## Dolby notification machinery

All 12 examined webOS 22–26 `audiod` binaries contain the following
symbols and the URI `luna://com.webos.notification/createToast`:

- `DolbyManager::getDolbyPopupStatus()`
- `DolbyManager::getToastPopupMessage()`
- `DolbyManager::dolbyAtmosVisionPopup()`
- `DolbyManager::startDolbyAtmosVisionPopupTimer()`

### What requests the popup timer

In all 12 examined webOS 22–26 `audiod` builds, `DolbyManager` keeps the
immersive value and connection status together for each pipeline. Either
update can complete the pair.

| Update for an existing pipeline | When it requests the timer |
|---|---|
| `setImmersiveValue()` | The incoming value is `atmos` and the stored connection flag is true. |
| `updateAtmosConnectionStatus()` | The incoming flag is true and the stored immersive value is `atmos`. |

When the pipeline ID is new, either handler calls
`addToDolbyPopupNotificationInfo()` to create the entry. That branch
returns without requesting the timer. For a matching entry, the handlers
call `startDolbyAtmosVisionPopupTimer()` directly on webOS 22 and through
the `DolbyManager` vtable on webOS 23–26.

Other events can request the same timer independently of that pair.

- `addDolbyVisionPopupStatus()` requests it when the incoming Vision
  flag is true.
- `eventUpdateDeviceAtmosCapability()` compares the incoming receiver
  capability with the stored flag. A change in either direction requests
  the timer before the handler stores the new flag.
- `eventSoundOutputDigitalMode()` requests it when a nonempty digital
  output mode differs from the stored mode.

The last two handlers pass the stored timer pipeline ID. The receiver
capability is separate from the per-pipeline connection flag. A timer
request alone does not imply a new notification. The static trace cannot
identify which events occurred in
[#90](https://github.com/josippapez/dts_restore_plus/issues/90).

### Timer scheduling and reuse

Disassembly of the timer function in every examined webOS 5–26
`audiod` build (CX, C1 and all 12 webOS 22–26 samples) confirms the
same pipeline-ID and existing-source checks:

- It compares the length and contents of the incoming pipeline ID with
  the stored pipeline ID.
- For the same pipeline with a nonzero timer source ID, it retains the
  existing timer instead of scheduling another.
- For a different pipeline with an existing timer, it calls
  `g_source_remove()` and clears the stored source ID before creating
  the replacement.
- With no existing timer, it schedules `g_timeout_add()`, stores the
  returned source ID and updates the stored pipeline ID.

The configured timeout differs by generation:

| webOS | Timer implementation | Timeout |
| --- | --- | --- |
| 5–6 | `TV::startDolbyAtmosVisionPopupTimer()` | 1300 ms |
| 22–26 | `DolbyManager::startDolbyAtmosVisionPopupTimer()` | 2000 ms |

The examined CX (webOS 5) and C1 (webOS 6) builds instead contain
`TV::getDolbyPopupStatus()`, `TV::setImmersiveValue()`,
`TV::startDolbyAtmosVisionPopupTimer()`, `TV::_dolbyPopupTimerCallBack()`
and `soundSettings::dolbyAtmosVisionPopup()`. Both timer functions call
`g_timeout_add()` with a 1300 ms timeout.

### Timer callback and notification dispatch

The callback and subsequent popup dispatch have been traced in all 14
examined webOS 5–26 `audiod` binaries.

- The callback checks notification-server availability. In webOS 5–6 it
  calls `soundSettings::getNotificationServerStatus()`; in webOS
  22–26 it reads the same member used by DolbyManager's notification
  server status getter and setter.
- When the server is unavailable, it calls `reserveToShowDolbyPopup()`
  instead of immediately calling `dolbyAtmosVisionPopup()`.
  `showReservedDolbyPopup()` can subsequently invoke the same popup
  policy.
- The popup policy retrieves the active Dolby pipeline ID and
  `getDolbyPopupStatus()`, evaluates the audio-output conditions,
  and obtains the message through `getToastPopupMessage()`.
  All builds check `getDolbyPopupDisplay()` in the relevant
  display-policy branch; a false display status takes the no-popup path.
- The light-toast payload is constructed with `message`, `type`
  (value `light`), `iconUrl` and `opacity`. The CX implementation
  references `DolbyVision_toast_bk_160.png`; the later examined
  implementations reference `light_toast_icon_dolby.png` in the
  corresponding Dolby payload construction.
- CX serializes the payload and calls `LSCallOneReply()` from
  `soundSettings::dolbyAtmosVisionPopup()` itself. C1 and every
  webOS 22–26 build dispatch the constructed payload through the
  virtual `showDolbypopup()` method, which serializes the JSON and
  calls `LSCallOneReply()` for the toast notification.

In all these builds the toast endpoint is
`luna://com.webos.notification/createToast`.

| webOS | Popup policy implementation | Additional audio-output capability checks identified |
|---|---|---|
| 5 | `soundSettings::dolbyAtmosVisionPopup()` | Active sound output |
| 6 | `soundSettings::dolbyAtmosVisionPopup()` | TV Atmos support |
| 22 | `DolbyManager::dolbyAtmosVisionPopup()` | TV and ARC Atmos support |
| 23 | `DolbyManager::dolbyAtmosVisionPopup()` | TV, ARC and WOWCAST Atmos support |
| 24; 25 (G2) | `DolbyManager::dolbyAtmosVisionPopup()` | TV, ARC, WOWCAST and Bluetooth Dolby Atmos support |
| 25 (C4/C5); 26 | `DolbyManager::dolbyAtmosVisionPopup()` | TV, ARC, WOWCAST and Atmos-capable Bluetooth earbuds |

The callback-to-notification path does not imply that every audio
output or pipeline state permits a toast. The configured timer delay
is not a guaranteed interval between displayed notifications.

### eARC receiver capability

In the six examined C4–C6 firmware releases, `ArcController::sendArcState()`
reports both `earcATMOS` and `earcMatProfile`. The receiving side was
traced in all 12 webOS 22–26 `audiod` builds.

1. `TVManager::getARCStateCallback()` reads `earcATMOS` with
   `pbnjson::JValue::asBool(bool&)` and passes the result to
   `ModuleManager::notifyUpdateDeviceAtmosCapablity()` (LG's spelling).
2. The corresponding virtual method in `DolbyManager`,
   `eventUpdateDeviceAtmosCapability()`, checks for a change as described
   [above](#what-requests-the-popup-timer) and stores the flag.
3. `isActiveSoundOutArcAndSoundBarSupportAtmos()` reads that flag.
   `dolbyAtmosVisionPopup()` branches on the result of this check.

On the C4 (43.21.96), `getARCState` returned `earcATMOS=true` and
`earcMatProfile=matprofile3`. Receiver support alone cannot establish
whether a particular track triggered a popup. None of the 12 examined
`audiod` binaries contains the literal key `earcMatProfile`. The trace
establishes no direct role for that field in the popup decision.

#### Codec latency

In the six C4–C6 releases, `ArcController::setARCDeviceInfo()` sends
`codecLatencyTime` and `offsetGain` to
`luna://com.webos.service.audio/tv/setARCDeviceInfo`.
The Atmos names `DDP_ATMOS`, `MAT2PCM_ATMOS` and `TrueHD_ATMOS` identify
entries in the latency table. In `audiod`, `QualityManager::_setARCDeviceInfo()`
forwards the settings to `AudioMixer::setSettings()`. This request
carries neither `earcATMOS` nor the track's `immersive` value.

### C9 notification timers

Neither the earlier TV/soundSettings symbols nor the later DolbyManager
popup symbols were found in the examined C9 `audiod` binary. Instead,
the C9 (05.50.00, webOS 4.5) `tvservice-dvb.pak` partition contains a
separate implementation in `/mnt/lg/tvservice/lgapp/tvservice`. This
executable retains symbols and debug information.

Disassembly of `observerpolicy_ux_policy_toastPopUpForDolby()` shows
the callback address of `_av_ux_policy_vTimer_toastPopup()` being
registered with `API_AUD_TIMER_AddList()` with a 1300 ms delay.
The timer implementation uses `xlibc_read_msticks()` as its time
source, establishing a 1300 ms delay in this branch.

The callback checks Atmos information through
`xpa_lam_dass_checkAtmosInfo()` and calls
`_av_ux_policy_excutePopup()` (original symbol spelling).
The latter can call `interface_sound_printDolbyToastPopup()`, which
delegates to `controller_sound_printDolbyToastPopup()`. The Dolby
toast creation path proceeds through
`interface_sound_createToastPopupForDolby()` to
`controller_sound_createToastPopupForDolby()`, which calls
`xpa_noti_createToast()`.
The partition also contains the Dolby Atmos and Dolby Vision toast
image assets.

The C9 `handler_sound_setMediaAudioData()` reads the immersive
field, compares it with `none` and calls
`interface_sound_setMediaAudioData()`, which calls
`API_AUDIO_SetMediaAudioData()`.

The API emits a media audio data observer event with a 33-byte payload:
a 32-byte pipeline identifier followed by an Atmos state byte.
`observerpolicy_ux_policy_toastPopUpForDolby()` checks the event ID
and reads the Atmos state byte. It stores the state and registers the
700 ms audio timer. The audio timer callback checks the Atmos information
and calls `_av_ux_policy_excutePopup()`.

The 700 ms audio timer and the 1300 ms video timer are distinct
registrations in the C9 policy.

The C9, CX and C1 therefore have identified Dolby notification
implementations predating the 2000 ms DolbyManager timer. This
does not establish support for the newer MAT caps reporting path.

### Further firmware observations

The C2/C3 webOS 26 sink builds also match the HD passthrough allowlist
and implement the same Atmos caps contract as C4. The earlier C2/C3
webOS 22–23 builds have the notification machinery but lack the same
sink caps-to-`immersive` assignment. These static findings establish
the presence of the relevant code, not whether a toast will be
displayed in a particular playback configuration.

The following additional implementation findings apply to C4/C5
(43.21.96) and C6 (43.21.98):

- `audiod`: `addDolbyVisionPopupStatus()` stores the incoming Vision
  flag without first comparing it with the previous value.
- `libpqc-ux-plugin.so.1.0.0`: `plugin::createHdrToast()` checks the
  current HDR type against the stored type and also checks two state
  flags before deciding whether to process an unchanged type.
  `uxAdapter::sendDolbyPopupInfoToAudio()` passes an empty callback.
- `pqcontroller`: `videoInfoParser::_parseVideoTimingInfo()` has a
  zero-initialization path that clears the local HDR field.
  On C6, a null `videoInfo` value triggers the reset.

## Scope of the implementation investigation

The static sink findings do not establish whether the project's native ES or PCM carrier
route delivers the field to the sink, or whether a caps update triggers a notification in
either route.

The code that sends the field was proposed in
[#91](https://github.com/josippapez/dts_restore_plus/pull/91), which was closed without
merging. A changed version ships since webos25-2.99.5, on the native ES route only:
[TrueHD Atmos notification](PASSTHROUGH.md#truehd-atmos-notification).

## Firmware evidence

SHA-256 and ELF build ID identify the examined binaries. Byte-identical
builds are listed together. The GStreamer decoder tables cover all
examined builds. The PQ plugin and pqcontroller tables cover C4/C5
(43.21.96) and C6 (43.21.98).

### `/usr/lib/gstreamer-1.0/libgstlgaudiosink.so`

| Model and firmware | webOS | HD allowlist match | SHA-256 | ELF build ID |
|---|---|---|---|---|
| C2 04.40.93 | 22 | no | `92f41f40b7004d19b8e25dddfe51b238b7cc1c74bfb8b874efdd7773a46bfeed` | `0ba975a30437a54707d33bc06672e71af74024e1` |
| C3 13.40.76 | 23 | no | `9a2e32f05658bfa09942c1f3645210b2c12808e583d7f671f469935ae95d9ba8` | `114a991f7fd049c0f24b2291e1929393f93e4d8b` |
| C2 23.25.55 | 24 | no | `a9c012247a6e83cf2f605bbd0a84ac508d3f381dcdd089712fb08373ffefcf88` | `6d90675e011b0354ceed96b12b26af93884a0cdd` |
| C4 23.23.30 | 24 | no | `22250f5d5094cb9b2e0afe5386590edc00261d28454b446e8737f36c27fcde06` | `45e8c39df5b5e76daced2a6420c8662c69718f8f` |
| G2 33.22.95 | 25 | yes | `792caa7e048a8550ec3c67e0fd4c9d94684d0633e0ff250a2bcbd0e29d538fe9` | `e9f48b12b3b8d4c2aaf5f00a8ce5153aed48eeed` |
| C4 33.31.69 | 25 | yes | `21ad477c010fc6cb2e6989ff263892981b9d26d28cd83d1736edc3331bf80745` | `102ae7f6ecf660ac0b55bc713554408490d00337` |
| C5 33.31.69 | 25 | yes | `90dba3ef32704ce4096bf1e6045d2879d0c2192d507bc04d1e8e98437f420a43` | `a7977a3e730e6d0a6c70eb3ddd2b9ae04ee45d7f` |
| C3/C4 43.21.96 | 26 | yes | `0180ba9fc389b7a9cf9a417adf1f2a576144d24b5b7aeefdf81adae53d83cbf2` | `e45c2ae0e841ff4abac2c57f32c12df233083f54` |
| C2 43.21.94, C5 43.21.96 | 26 | yes | `8dff6d1b17f0d451e9965247ee1741fbb9f7081e1c4e818db05db9f30d225d35` | `df3e2257162b0dd301825e765703da5224c7ab1f` |
| C6 43.21.98 | 26 | no | `883093db3a2b9b518ddf37231eaebb7b62723737dc9417510f091a929906bde5` | `e2a0c6708449c6517a4bb6b3c3db571bc3bef001` |

### `/usr/lib/gstreamer-1.0/libgstlxaudiosink.so`

None of these builds match the HD passthrough allowlist.

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| C9 05.50.00 | 4.5 | `6988ab004c5659981201e2c0df6d059d04a40af08a659c0494b7849852b84504` | `add1071bbc4bd2cbd4f1f2ecc1797b36d3007967` |
| CX 04.64.00 | 5 | `d2eb5895a546a7fd91149fc219c51b61d1e04f7eb36752ffc045aa1e6220d213` | `1abe65291be395ae7d9651d974d70ab4c44d9475` |
| C1 03.53.45 | 6 | `a3e8dc6ad3ed584c29008ca48579eed94ac7b27284982648f9d65d2a32d26f8d` | `31e08953c1da7536ceb3dd4f4ccd6c2899f8ad73` |

### `/usr/lib/gstreamer-1.0/libgstlxaudiodec.so`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| C9 05.50.00 | 4.5 | `4568a172061982870fd8527715b506a8e7749ed42d485b5ed3721fa9f94f6372` | `39f494500e986eb8b318589fef57c0367d43bd5a` |
| CX 04.64.00 | 5 | `ae11095d4496f65037ce9a36dae913e09f3249519e201f7cfb4a3905434c2c6f` | `73de7d71fc0edeef543dbc3132319288a00e44af` |
| C1 03.53.45 | 6 | `e1f1e251ccfdb7317c29d18ff967bb9c4a645feb91c962c0e84bec5893c15b4c` | `513b20b28bb890c72d99c02f6167bc827446e27e` |

### `/usr/lib/element/libelement-audio-decoder.so.1.0.0`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| CX 04.64.00 | 5 | `4dd790f6dbcb46805ae7a045ec9019bb147849ee4459155cbc83079dba4d9ce3` | `d3e452bd43585a7c31305bbad1827be6e6521f39` |
| C1 03.53.45 | 6 | `14150cf95a6b37ffe5e86ca82dbda5d9ddc6773ab8ad47bc6881c3a6b8f87af6` | `5bb2e741971a8a3d4d6d78ad56f589a43c23188c` |
| C2 04.40.93 | 22 | `cd36ca9057a56cc2700e74432dc849be14e83c465b2291a34d1ce9029ba75e5c` | `35f824ca5fa413bf4cf84a37b09718002556dd18` |
| C3 13.40.76 | 23 | `20eddf042d48115b98b219d5d2fb14eb24b9be150097aeb2cc0f12d093e3a23d` | `40e135da347e7ecc3c54b83027a0c3f56e741294` |
| C2 23.25.55 | 24 | `1260d38b2f13425ae7711675f005db7f8cfba186afdfbfb08d7b2a08e78d7fca` | `c8491fff4463f756dac0ea63b883b272b063a425` |
| C4 23.23.30 | 24 | `c96fb7bf30d936b50bb699b4087cf575621de606c10b6a1a900ebdbdbd913bd1` | `08af9b8ac3117069447369a3a9a9bec2ce0f2393` |
| G2 33.22.95 | 25 | `99d0d68f3eec4c5198e3c474f5b36efc165363d3a505ebce346a2278fe35cf59` | `7d2b3ba58f5a22aa8600112fe1871ba82fe4bf35` |
| C4 33.31.69 | 25 | `77863e25d819d380abc6148ce8077380d2be6034b462547691ecaf8bbb3a0c18` | `4a652e9d751edb0246349195bec7067059fc559f` |
| C5 33.31.69 | 25 | `190ba68adca79f78d75b8e9fe7787c9d76112cbc8b69b9dd8ae787c562f9318a` | `d78986e097c44d670ce8a0cc8aab0e27da9d44cf` |
| C2 43.21.94 | 26 | `54fc9d2a90749c667cf3064a7cfe78c88624145abd0012f7027a9cde7089b821` | `ee5fdb6e4987fb0e9750e76d62e8a38ab246c338` |
| C3 43.21.96 | 26 | `921d48efddc09653fd41b141bff9500ac8b59b4a1bdebc94df65bbbc6a6aa2d1` | `eddf0a290c8df2f74c31de11be320cb32443f8d0` |
| C4 43.21.96 | 26 | `692862c69a56282314e28eeb0399ee795acbbc4e8b373d4f4895a5cf015a9e31` | `aaeb5e6c22ca8194267716dc7d6acf35ffab58a8` |
| C5 43.21.96 | 26 | `c263352e355fb66cb4e3d8b015b627fb1e2cb6c7c1c9e041a7e895941c7124bc` | `821ae94e9d8ca621aa15e9ec18a28e010745bd40` |
| C6 43.21.98 | 26 | `fc72f17d11c3601c35cca0f9f0cc32846ac2633fa8121ac2aceac7cd7d55a0a3` | `2fc925eb7e070770676545515b4d5f795dcdd1e9` |

### `/usr/lib/element/libelement-audio-sink.so.1.0.0`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| CX 04.64.00 | 5 | `a146f11f89ff53351ffad867f968c13aea91e6ec161bbdad48ede48c8ada4523` | `bcae60c3b881a886c6758fef33c9b642a922102d` |
| C1 03.53.45 | 6 | `b37ca79ae07710ac30fc84e5e046e5e13ad4488dc5be2d1cb7a6a50fc9dac301` | `1bf3a5ac9512bf24e1433922e505ade037c75ac4` |
| C2 04.40.93 | 22 | `d11d2016b1655861be740dff5126084d034317d4a01db4856dced72a59825683` | `f0e7ac91de2c6064a053948fbb3ea9f384664283` |
| C3 13.40.76 | 23 | `cd671008a61a5870e563256d0784f788f729d531c9a727ed8982e8a5f2eff9a0` | `82849c0ca8f50e26f5f9aeef916eac52eb06b23c` |
| C2 23.25.55, C4 23.23.30 | 24 | `4ef2734131b0195b01ffb06152a546f351577aefa78735bc80156a7220d92d3e` | `cc4843d44caf05bf88dfe7ae62a410b3e76f134c` |
| G2 33.22.95, C4/C5 33.31.69 | 25 | `fa4cbbc904168c2633ab2312da0fe14928ff2a5529e75c3774aadda9d8f373d4` | `59474217e174a22f02d4e258092707b9fe963f94` |
| C2 43.21.94, C3/C4/C5 43.21.96 | 26 | `86b2b5ff0d9d2fa00dd2c815c3cb1e7fb5533bb2ddb95a11802506a6392c64cd` | `6e4d08fa7d5d1b9a1a5049d3fe1a47ba319873f9` |
| C6 43.21.98 | 26 | `c092de5227740495d475767398f800594f27da4783f8b8cb6c2e3c5b477b37c5` | `3e8431f3c6160d9d2633549e267e74cbd3bee4ba` |

### `/usr/lib/libpf-1.0.so.1.0.0`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| C9 05.50.00 | 4.5 | `628f52f3d0f5c7211779b8ea6042aecc3f4a98c4ead9a0575ff9a843b744f1bb` | `72bbdfdb9d808d9b35cf2374194a0ba7af84807a` |
| CX 04.64.00 | 5 | `633df77bf53f383696df8dcb9aad070a367a2f24081e4aca88f4b843164433c2` | `e0059080cedc33c6eeb0515b80b49f7d5c1968fb` |
| C1 03.53.45 | 6 | `603bdfef9b52548ebfcba51a6a9d30db080f76355b2c876efa641675b69cc8b6` | `323fdf0ea352562d8eae0a5fb436a4134ee43fb9` |
| C2 04.40.93 | 22 | `6c51dba6ac68cf3c5d7350b6a1cc28970324a1cbdc46062db1613d963cd5d016` | `d6abe61cc1526da19644666eb7a9f2bc9b3f95d1` |
| C3 13.40.76 | 23 | `b2c44284deb0fa6c1806937f2570b23e415894c6c32ac00bbf1d0e8f7b4b1fcc` | `24b92eb293a7b7a8674700dcd0136e9912d93163` |
| C2 23.25.55 | 24 | `bb4572801b43d56f2b395e03b6ae562996f48defb8bafbec76358dc69b29a262` | `6398a0dfeffa462c96a778bb9e8ffe576a55dac5` |
| C4 23.23.30 | 24 | `12ed31a71ae2d67731b8e4f44a881a8471a7f3ca9f05919bcbeeec641b8ef817` | `6e26ef3a3eb1620533db3145a1ac68d382249ff1` |
| G2 33.22.95 | 25 | `e8a966b26476f647bfcebf02b08404fc52f0198c52195e37354baa3d712fc36f` | `b899653c022d709e719c15d95091fdd0859d95be` |
| C4/C5 33.31.69 | 25 | `03211e3d4a9d73bf75d16d4001d051f86762d215056d38aed118c7d4dd20b374` | `f9577495fee930ee0ac27ac633776c8980484b80` |
| C2 43.21.94, C3/C4/C5 43.21.96 | 26 | `cea18677d923ce707bab319c7bc0292a1f2071b708e7e8d1cdd37d4328ae5129` | `26af572446d8e28c86c5fd82978c821744744eec` |
| C6 43.21.98 | 26 | `43d0233078fe9f057963ff8c5b1ae5ae0a0bb80a353921e8ea681053a716b0aa` | `01e10d7a9cfa7dd8fbbac338d65266072e62654c` |

### `/usr/sbin/starfish-media-pipeline`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| C9 05.50.00 | 4.5 | `19d9d60de81e15a84b39d284e9f7ebaa17aac90bfd426b88d4b55220b48d073f` | `2daa5cbb3175ce7d0d6f206f856144459b3feec4` |
| CX 04.64.00 | 5 | `824221ff6d5be28c62426584b3b3f3c7e13a92ca9e1709cdcba0afcd748c9ee2` | `604125edfb142e591e736ffa547a3e827e708011` |
| C1 03.53.45 | 6 | `b64ad0020c362bd4407dcb51d507f12d471c1cfb490205a155933d5c8b70415b` | `b2209927174e274818fee797f5fd7564269d83ba` |
| C2 04.40.93 | 22 | `104b8438b09150b12f645df2d14b839eb0094da5b43f292ab81a353a174ba9e5` | `f34fc950f7b29d8bf5eb4d9e6a387989cdb01523` |
| C3 13.40.76 | 23 | `e6ef86beaddcaf9427860fca703cfafb90db19139a46142e41668070b02d4221` | `ab5267dcda4562294d2f13ee6298ab8606aa910f` |
| C2 23.25.55 | 24 | `5320077cd6c8b532801990d2992314364ba996554f99620d532a6b4f3f619bec` | `b9d13206b6fad713e0b731cd7994f83bcee03369` |
| C4 23.23.30 | 24 | `18dad929dd42b5bfb8cb6bc9803f063aa448e2da7c8a248f7cb99e4dd764ac80` | `ba63f5612769a978b91275aa9d6112725933fb41` |
| G2 33.22.95 | 25 | `d9980f3afb13b76779b2f457c5c8e47c283bc6f0a26c81e9661ebcb1a61c612a` | `219c3ad25ba3cfe2df01977d5febfec7e1f0815e` |
| C4/C5 33.31.69 | 25 | `e9ecb5e99ee05058235a03051a92e74f65409882bd6241f074e56770b8fd9c65` | `703438cce8296a367adbfd9722d21a865889bf3d` |
| C2 43.21.94, C3 43.21.96 | 26 | `213713fe3609548a7b89799c050a1a8c2dba91d456c67f9c350ea0ec4ad1ecb5` | `46404bbc9493fb3c2cd640c7c79fbfef654712e4` |
| C4/C5 43.21.96 | 26 | `695875f77701d7ce356b9b424738ab8d3982efe63ae85239e355dd23d98ae939` | `9174a8b6ce6b3ce035ac8b693bdee65bf6fe5c48` |
| C6 43.21.98 | 26 | `89c5281168ac4c92be68e7be5e97803fece7c5a5f248da649cb966b1b5158f34` | `29317f6eae1f2f45edd5a58a5f82dfef52de36f8` |

### `/usr/lib/libav-proxy.so.1.0.0`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| CX 04.64.00 | 5 | `0ff28a4fb570a570912173ef37c6482d5e7ecf7097919719b19ac4a3b36eb851` | `a52b8f01e67a315f127a94f254e0e336f8adadd7` |
| C1 03.53.45 | 6 | `bcbd9740e258131596d3ed3be050cf65018a2aa9e1a1e2d0fe90ee83c62fbdfe` | `a8470c7219a4112b3c0de06867957e10e80aae78` |
| C2 04.40.93 | 22 | `8ae81e169c4f61bf30fbab15fc084ff892485a19fa289b55f497997e74441531` | `2a3588838a88496cc947906eaf8755b97eab4662` |
| C3 13.40.76 | 23 | `f80be12263eb9ed2ae5183d20ce48d03c4d1beeb1b7489a7d212807e1e1c1675` | `edbca0fd440664eb4866e2a8c5c9d1eac97be7c8` |
| C2 23.25.55, C4 23.23.30 | 24 | `2244deb07d7080c51ea82a13e8f8335d079c112f554b1e22293867830d0a1207` | `deb22e147d8491f5ef13b0072c38a41e8fd344a4` |
| G2 33.22.95 | 25 | `81765856be37594708e2fe2cc827c0c1609737e029319890290b0cccaadb9d85` | `3d467c48adacdc71ad2b975ec0b6a5ecb8a448aa` |
| C4/C5 33.31.69 | 25 | `e2ffcb4796356c938bd90198e87ed04279100b59ce104efcf99a7290fcef7731` | `b4d85c5285d37dd9940d6b16b52e707bc14c3bec` |
| C2 43.21.94, C3/C4/C5 43.21.96 | 26 | `401baca902f53cf7d2bef08ef8f96987ef08a579fd89f2e47ea082ca658ab531` | `cab577e5b2b9a7df8ea0c07bffe73660caa8fb7b` |
| C6 43.21.98 | 26 | `060c61a9b39a52d31000b224cb514ad83db56a8793a237665d8d5df5cdb8aafd` | `e67a232a6a295472a0e432c5e2555556742b0d9f` |


### `/usr/lib/libav-connector.so.1.0.0`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| CX 04.64.00 | 5 | `68db4cf4d11d2d0996502e48f3b04d4333419a3529e7e772236d07445d6d67db` | `39c6653f9177cf14d4ddc0bb45e594bad31fac60` |
| C1 03.53.45 | 6 | `c7cffeb1437f3b785782467cced052cefa3ed3f9d0a7689bb49db3b494f5aff3` | `396fd1f730fada0e98e6b9585e7c9818d8445b2f` |
| C2 04.40.93 | 22 | `e9b7adb2c89a90434db0852afa01be6e6b99c99f98a332cafa160012db5671eb` | `74c4b3e441cf8cd7066a1503e61195acc3a6a6f0` |
| C3 13.40.76 | 23 | `a710b9838aea519d8ab24688c9f6bd88d10a5aad305693bcfe90217fa9bb9632` | `3a4242e5b48111dd363531b4c929fc6df90ec1d4` |
| C2 23.25.55, C4 23.23.30 | 24 | `b1edbb56dfa76f4bdb1dbbf9e960eeecfae7ca269b17c851ef7968a5c6d3329f` | `4ff9a37f82a7415d028c7ff08a0d89b789015bab` |
| G2 33.22.95 | 25 | `18eae1b2c2bbc892b06517040a632ca2564fbe5d6c76e11c68e6486235181ebc` | `847c04f2df922561d04aca4ce9b0af00bdc6fcaf` |
| C4/C5 33.31.69 | 25 | `ec3254d976061ce091f6db7839cd18a864b0b73b0a0f823ce466293ea23341fc` | `b8cfc9dcfc03f55da5a5f54bb4665172ab9fd060` |
| C2 43.21.94, C3/C4/C5 43.21.96 | 26 | `907ac775b2e717fdcdc70131810bbe847b30104842fe27f091167cdb0d17693f` | `593578669d1064c54f7691045cf5a25576d0231d` |
| C6 43.21.98 | 26 | `72732f16266c42a58118d68c80c39da8a93cdce1880063f08c02e2d27298d891` | `d9cc86ccb4f5273748f1f9ff2d6472f687bf66f0` |


### `/usr/lib/libav-proxy-wrapper.so.1.0.0`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| C4 23.23.30 | 24 | `495f1a398440415640aeca1a756b67b7bae5c332a2d61210f1201ccf1dcbdd30` | `5adbfb7dcc0c4dc39777f9a32dc73aace5307b9f` |
| C4/C5 33.31.69 | 25 | `2f9b8161f830c81cc65202cfd39dbbe660de284e4bd755e952c1952f1eee706c` | `56fedd28307e168c44bae3fd5cbe97519230e3b4` |
| C6 43.21.98 | 26 | `76ca150cc5edb356ad9f278cdee728df2120f9e974017242b95f49c04d49dc6e` | `f151c4ba608b230ddde95567434027b71a7bd64f` |

### `/usr/lib/gstreamer-1.0/libgstlgaudiodec.so`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| C2 04.40.93 | 22 | `3be7e2fd06306740519d7d9672f38de04f5235cb79cb405aaf04b9ae7bf85a22` | `f740bf9f63fe5ec430d341ee4c6d7e30981bae4b` |
| C3 13.40.76 | 23 | `887421c88c2563e4ff342e00c0b5ce8f784cea55e73a5561b286cb1de2662299` | `8fbd4275ff61c878308f10aabb047f4154067023` |
| C2 23.25.55 | 24 | `8636d0d14695fb8b43334ee86f52a49185339bf849a98f3f23351ac30af8c883` | `d8133c5487609a29b9ba4725b9f2179f951599f9` |
| C4 23.23.30 | 24 | `a0dbbbe89c093f52797c7a7b53feab41ebed03a0ad21047120f8147ee267ab51` | `db92fa7cc5bfd93938b94b23aa87ad9a539d5d10` |
| C4 33.31.69 | 25 | `6675328d8a1c642bd49321844fd348fb8a387d17828218580008c8b6eb2e4abc` | `dc3c58c746aec9887c87cf74ae71641c53172884` |
| C5 33.31.69 | 25 | `84db367e1ea3eeb4b589bf63910140cfd43ea77f2db124ae6882fbee8ebb6bb7` | `643a536fb3a24892c4e0cad547492831c3ae243e` |
| G2 33.22.95 | 25 | `d90583accf41a14544fd243b258b9c20a7538b65e9bd3de4d67c854f6dd09720` | `d1f03f6acd18b16c59d846a12a1c9acbbfa5b538` |
| C2 43.21.94 | 26 | `f49f1cf275b4c4e9440ad9ead37bfba62be634cb293d41cbf427ca70f249a942` | `20e4527784998a18b8e23385654600188bafa666` |
| C3/C4 43.21.96 | 26 | `9f562514c7b87120b6ccae05f2955a0dee40f4287a7824c11ab5a6afc302cc16` | `2193f2863f61a63adc3a12f35b1ab97cde1b9546` |
| C5 43.21.96 | 26 | `319498ec5460a94839eb8225d5cdd76bfb86aa518e8b627069df5d90f4d21f77` | `427c751d40eb69b641741eefa7eed51689245e97` |
| C6 43.21.98 | 26 | `c60e797dc7fbf9c8b6999dca7e9f83b57b842d5f6482e650cb0d2417c8a39849` | `e227dd20e371bba26d5997cd68a7ccd0c6a0ecd5` |

### `/usr/sbin/arccontroller`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| C4 23.23.30 | 24 | `c0dd82f5acc26304f70f866a5ed2f39a3351f78711885e6954e7ec7f1e1c1fc7` | `55cb096ea770243d47aa2edaf29bb310aa224ce1` |
| C4/C5 33.31.69 | 25 | `29d640ae64eb2d9dd4496ae33b6b2257e9ad8a14b4d97d335ed742f1f75d5d0a` | `c070b0e65cb146f5f14dc7b745cab04ecbdd9c83` |
| C4/C5 43.21.96 | 26 | `8a7cd16899e1bef396ed50cf85fc1a5a1026802e4b6445f699ce8c06877dd102` | `49a792aac7d9ab72f72f0ad9b8988c2a578fbc91` |
| C6 43.21.98 | 26 | `53b9cc7443cea8e1d46b5297ad39cc399b0ec6d9755ed628dfa0732c7f3b0edb` | `5dfe45fa78698d3ad42ebf03819989a92cb2b9bc` |

### `/usr/sbin/audiod`

| Model and firmware | webOS | SHA-256 | ELF build ID |
|---|---|---|---|
| C9 05.50.00 | 4.5 | `200ee10bd3265b1372152758af87ff6c55fb26f004301d5363d2e9f2432c6a69` | `6155fbf1dd166c2b668dfdc2457c98521c4e3ca9` |
| CX 04.64.00 | 5 | `d0d55d76d97207465ce7d4527d59fe4a12d566949cc32ed5cfb483df663eeeb2` | `b316145a8d18f66d6e9cb75690422ac8eefe716e` |
| C1 03.53.45 | 6 | `c2eec5561205ef4f9f56b06810ace2b579a3611d5f180b94ead163c944340bb2` | `ef198f2354a7da8569660ab3c4e6a6b431d40c51` |
| C2 04.40.93 | 22 | `1f3b06a4209a47db48839570d2d3819e97a6ba881e56f14db5536fa059c35ba6` | `e66ca59724060f213814efb68183203fda4cffaa` |
| C3 13.40.76 | 23 | `349190a71d26345459e289dbb195a3f0f15ca3834c4559d8f60acb33c283f390` | `1c88e25280ca46ad211aa9c31af71621dfcb72be` |
| C2 23.25.55 | 24 | `f2097052bf39d3ec344d1e5b8f269b5a59c31e59d1417ced6d43e93101c55cdc` | `8599bc8f5320d351d4e63026d17a341c0e08665d` |
| C4 23.23.30 | 24 | `e7c2d6a541e66d5742feff157126336e17c439a599857f5adb7bb8f53cddca4e` | `a37809f9462dc3f7f0c79979dbda6c32f87c9c97` |
| G2 33.22.95 | 25 | `f4ed77efbdd0dffdb8a21b72f1d76ca299709c708640523198c9ecf7cbc2577f` | `f5b2b1f69de2bb9283004006036fd76ae6da0272` |
| C4 33.31.69 | 25 | `693fd015c2a712222d9d3c747b05ad6ac8e61c327bf6d1212b9e15717f42d769` | `84c91ca50f5b5bfa8903b33277310f24aaec473f` |
| C5 33.31.69 | 25 | `5276eb9ef4cc08ca7cf708457d719f54e2a3949c7ce3673b15cb443996af2a1e` | `0ae01f1fe559fd777f4ec1f61d33e7d0ffa72606` |
| C2 43.21.94 | 26 | `b29287908169e90a26ca83db4459292513aa8ff3de6ec6fb32d693c35d7bbe78` | `c7b2394abf56e536344963f3f89b7beb2fda19f0` |
| C3 43.21.96 | 26 | `91bddf27adf191f18b773a07ffc7c4045c6e8b9a503ca841286ee2d79b331bb2` | `608e9181ff4876f8a88c04868130b7526ebec449` |
| C4 43.21.96 | 26 | `f1e415078c67a03f9e34dbe7d33b59405969ee59d7b751de6a6782e4888c180d` | `a5401b0ae2dab62730e588466074564f807e2239` |
| C5 43.21.96 | 26 | `6e8687eba1431f57b06d60da222f8a2ac8da672c942c3ab41a6a2ab9b6049055` | `7102fcd5b684373276d0f362c197a16fc784d094` |
| C6 43.21.98 | 26 | `f059d896282eaa358455611297663a4232d1119a88ace3832995f9dc33b93ecf` | `88d2c1278c538bd538b591ae17ec44873eaf8ad7` |

### C9 GStreamer and ACB components

| Stock artifact | SHA-256 | ELF build ID |
|---|---|---|
| `libplayerAPIs.so.1.0.0` | `42d4ba02a22653c63fe18fda5a1f7f7cb64c985b333e1295ab3ad5c6936d70a9` | `2f7c492fdc49c496410990afe691d571d5a9fa2d` |
| `libumedia_api.so.1.0.0` | `84d060e3baa2f6f41e99bea82769b63e2735890fff0089a226a2b95f9eae67b0` | `fd7c7d2a1d28dd47bab118e16f2009be0d142716` |
| `/usr/sbin/umediaserver` | `dad544dffe93105f79822a2650c3454ff8d5ee412ea889c6fba6b2429c09a8b7` | `70595270ad89cb6c93bd48a066e8e22c6298eb01` |
| `libpipeline.so.1.0.0` | `2269d8ba4412bf85b57895e19453b039726af3556b4a1737e4f20d18c6bb77b8` | `2b381cfb9f01bf43955b1661a0424098d1b42c6c` |
| `libpipeline_mgr.so.1.0.0` | `e9f89a4adfd2980af26a72492d2182e3dc4ff2cabf39ec8285bfa225cc92a079` | `08803447d37f2dddab3e99a07bbe47fd8789e12c` |
| `libums_connector.so.1.0.0` | `9bb31d67f568495f36b778743024f1f1b780d8302dda24170edca09848fb33f7` | `d0433fa70fb292fa8a242130cd85dc1ff6294c30` |
| `libums_connector_impl.so.1.0.0` | `0cb7a5785686fe0aceddf95b4985c73fdfcf06e2aff3eebd9aa27b48443e229c` | `f709b7bbed217c12957498ab0cd717f07130bce4` |
| `liblxa.so.2.0.0` | `ebb438aab11f3847f05df7c0e8a2f06af4130d47398106aab8dc21571e604bee` | `eb69b14670b6808ef169c54c4b9a93c35b64fbc6` |
| `libMediaPlugin.so` | `f3b189b7d725330569f9f692649bc899e42eafe0f020099ded730cef85897264` | `61fc0c6b9482010c4d25a555837e90450a0e232f` |
| `libHbbtv2Plugin.so` | `3869046beda2d6568d606b08be783db4f0c933a8f79b86d19ebb2f61a8b0dee7` | `a74d6eb9dcbc45b2c13932a22b583038e8220c58` |
| `libAcb.so.1.0.0` | `1e42cf8db6db9c9f7d955c96443d19f70c4f71b86b7595e93e1cdd566839003a` | `576964228923294a3816a54247988fc86b9381ad` |
| `AcbService` | `76c1c226c870d641a3e3913953fb2fb27d40beac4c8035ca3c87f92da4958db9` | `6671b55db4a4fa0ae8ecb56823817a0f6a25e98f` |

### C9 TV service partition

| Model and firmware | Component | SHA-256 | ELF build ID |
|---|---|---|---|
| C9 05.50.00 | `tvservice-dvb.pak` | `d645dd7c221e1501cf946dcb50a35ac33856ec28b0c9c68fc70b41604134f367` | — |
| C9 05.50.00 | `/mnt/lg/tvservice/lgapp/tvservice` | `c40f6260de0b49664753a7e9d41a917efe7b0cb17a873e49d65ec45527f51abb` | `f9eb33c7dbddd64afab0bd9e1f158a9e657972a0` |

### `/usr/lib/libpqc-ux-plugin.so.1.0.0`

| Model | SHA-256 | ELF build ID |
|---|---|---|
| C4 | `a7e1273c1260eb26d912f3fa6321c1d550ee716a750bb6aec07ec0e9bcddcd03` | `6fe8f61824f63b4b25d28ed7e3a61a76f6cdebc7` |
| C5 | `2eb0b7db711de30d63bdb01dbd132b1f3393abf70fe55cba67c1db612ebae953` | `03a5565bee475a34a58f3b05c7acec9c7b83b335` |
| C6 | `21f216519afd0db4dc7a57e0a086217634835afc3a74e094a4cc392a07709589` | `9f7905e375e4a591279feaa9a1af01f9df45c4e5` |

### `/usr/sbin/pqcontroller`

| Model | SHA-256 | ELF build ID |
|---|---|---|
| C4 | `d3604c9808802839e36bd0c9051579df0ae79e7170b0958a94a18d9ef59ab43f` | `9684b915827ecea99d2347ea44d1e1856dabce8c` |
| C5 | `15b688b48def7be299ced7999b78a9108f1c6c158909674a9d7920fdf61dc102` | `08045096fdb2f5731035f9b8335420bb4370d511` |
| C6 | `cc46f5fe089591837bcda827be90b2c5454eebd77362dc1dc4650c7b417f100b` | `b740ffa9563a9ab731bf84ebf00576362caaf729` |

### C9 LX decoder instruction references

| Operation | Instruction address |
|---|---|
| `lxadec_get_atmos()` | `0x6c8c` |
| Create structure | `0x6ccc` |
| Set `stream-id` | `0x6ce8` |
| Set `immersive=none` | `0x6db2` |
| Set `immersive=ATMOS` | `0x6ed8` |
| Create application message (`gst_message_new_custom`) | `0x6e6e` |
| Post message | `0x6e76` |

### C9 browser media plugin instruction references

| Operation in libMediaPlugin.so | Instruction address |
|---|---|
| Compare with `none` | `0x3f9b2` |
| Add `context` | `0x3f9ec` |
| Add `immersive` | `0x3f9fe` |
| Add `audio` | `0x3fa0a` |
| Serialize JSON | `0x3fa10` |
| Call `PlayerBase::setAcbAudioInfo()` | `0x3fa2e` |
| Call `Acb::setMediaAudioData()` | `0x3f926` |

### AV wrapper and connector instruction references

| Model and firmware | Wrapper to proxy call | Proxy to connector call | URI address | Async dispatch |
|---|---|---|---|---|
| C4 23.23.30 | `0x395c` | `0x621e` | `0x3b714` | `0x1538c` |
| C4/C5 33.31.69 | `0x395c` | `0x621e` | `0x3f688` | `0x1875c` |
| C6 43.21.98 | `0x3a7e` | `0x645e` | `0x4b834` | `0x1b5ca` |

### CX and C1 timer instruction references

| Model and firmware | Timeout argument instruction | `g_timeout_add()` call |
|---|---|---|
| CX 04.64.00 | `0x9c3ca: movw r0, #1300` | `0x9c3d0` |
| C1 03.53.45 | `0x208766: movw r0, #1300` | `0x208778` |

### C9 audio notification instruction references

| Operation | Instruction address |
|---|---|
| Store Atmos state | `0xcdeb4e` |
| Load 700 ms timer argument | `0xcdeba4` |
| Register timer with `API_AUD_TIMER_AddList()` | `0xcdebba` |
| Update Dolby Atmos information | `0xcdebcc` |
| Audio timer callback checks Atmos information | `0xcdede0` |
| Audio timer callback calls `_av_ux_policy_excutePopup()` | `0xcdede4` |

### C9 function and callback references

| Binary | Function or operation | Address |
|---|---|---|
| LX decoder | `_gst_lx_adec_send_media_info()` | `0x6c30` |
| libpf | `Pipeline::handleBusApplication()` | `0x66cb4` |
| libpf | `Pipeline::handleAudioInfo()` | `0x660d8` |
| libpf | Audio-info callback dispatch (event 7) | `0x6623a`, `0x66252` |
| Starfish | `StarfishMediaAPIs::handleAudioInfoEvent()` | `0x43888` |
| HbbTV plugin | Call `Acb::setMediaAudioData()` | `0x158758` |
| libAcb | `Acb::setMediaAudioData()` | `0x15c24` |
| libAcb | `ACB::AcbCore::setMediaAudioData()` | `0xfb5c` |

### C4 43.21.96 GStreamer and Starfish instruction references

| Component | Operation | Address |
|---|---|---|
| Sink | Create message structure | `0x176b4` |
| Sink | Obtain stream ID | `0x176be` |
| Sink | Read caps boolean | `0x17712` |
| Sink | Post application message | `0x1778e` |
| libpf | Check structure name | `0x8b536` |
| libpf | Check immersive field | `0x8b580` |
| libpf | Audio-info callback dispatch (event 7) | `0x8ae66`, `0x8ae7e` |
| Starfish | Check internal flag at byte offset 1036 from `this` | `0x4e690` |
| Starfish | Clear flag in `avcConnectedCallback()` | `0x51964` |

### C9 TV service instruction references

| Operation | Address |
|---|---|
| Load 1300 ms delay | `0xcde9c0` |
| Register video timer | `0xcde9d6` |
| Call `xpa_noti_createToast()` | `0x952332` |
| Read immersive field | `0x76dcc6` |
| Compare with `none` | `0x76dd04` |
| Call `interface_sound_setMediaAudioData()` | `0x76dd12` |
| Call `API_AUDIO_SetMediaAudioData()` | `0xc9fd76` |
| Emit media audio data observer event (ID `0x0040000e`) | `0xae2f46`–`0xae2f56` |
| Compare observer event ID | `0xcde8b8` |
| Read Atmos state byte at offset 32 | `0xcdea28` |
