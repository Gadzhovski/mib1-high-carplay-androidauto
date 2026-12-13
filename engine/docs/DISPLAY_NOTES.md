# MIB1 High display path - static findings

Source: MHIG_EU_VW_K1540 firmware (MMX `mifs-stage2`, `app.img`, `efs-system`). The user's unit runs S1054;
re-check against its backup.

## How the screen is composed

- `/eso/bin/apps/displaymanager` (started in `startup.sh`, prio 15) is an **NVIDIA OpenKODE window manager**:
  `kdManageWindowsNV`, `kdAcceptClientWindowNV`, `kdAcceptClientStreamNV`, `kdSetDesktopLayerPropertyivNV`.
  It composites with EGL/GLES2 and hardware layers (`libnvcwm`, `libnvdispmgr_d`).
- Other processes are **clients**: they create their own KD window + EGL surface (`kdCreateWindow`,
  `eglCreateWindowSurface`) - e.g. the Java HMI (JOGL), `media`, `browser`, navigation, `io-media-nvidia` (video).
- A client window is identified by its **CAPTION** property, which displaymanager evaluates as a number:
  `"CAPTION evaluated to 0. Most likely CAPTION string was invalid"` -> caption = **displayable ID**.
  `io-media-nvidia` takes a `VideoLayerId` parameter for the same purpose.
- Visibility is driven by **contexts**: the Java HMI calls DSI `DSIDisplayManagement.declareContexts(...)` once and
  `switchContext(id)` on every screen change (`libdmfw.so`: `DSIDisplayManagementImpl::declareContexts/switchContext`,
  `setOpacity`, `setPosition`, `lockDisplay`). A context = set of displayables (+ at most one video-capture layer).
- Video-capable contexts exist already: `activeVideoDisplayableId`, entertainment context `C2_VIDEO`, analog TV
  (`/dev/nvcapture`), MOST TV (`asi.videoovermost`), RVC.
- Screen: 800x480 (`-rvcTargetW 800 -rvcTargetH 480`); HMI render window up to 1600x960 (`-rwMaxWidth/Height`).

## Implication for mibcarplay

No hijacking needed in principle: our app creates its own KD/EGL window (or OMX renderer stream) with a
caption = a displayable ID that the HMI shows in some context. Options, best first:

1. **Reuse the video-playback displayable** (the one `media`/`io-media-nvidia` use for USB/SD video) and get the
   HMI into the video context while CarPlay runs.
2. **Own context**: call `DSIDisplayManagement.switchContext` ourselves to a declared context containing our ID
   (risk: fights with the HMI's own context switches).
3. Java-side: a jar in `/eso/hmi/lsd/jars/` (already on the HMI boot classpath) adds a "CarPlay" screen that
   switches to the video context and forwards touch - also solves input (DSIKeyPanel/TouchEvent are in the HMI).

## To read on the live unit (phase0_probe.sh collects it)

- displaymanager slog at boot: `declaring context #=`, `Managing window id`, `displayable` lines -> full
  context->displayable table and which caption each client uses.
- Which displayable is shown while a video plays from SD (play a decoder test clip, then dump slog).
