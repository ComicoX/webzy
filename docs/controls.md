# Controls

| LG remote | Desktop | Action |
|---|---|---|
| Direction pad | Arrow keys | Navigate or preview seek on timeline |
| OK | Enter | Activate focused action |
| Back | Escape / Backspace | Close overlay or go back |
| Play/Pause | Space / P | Toggle playback |
| Rewind / Fast-forward | Comma / Period | Seek backward / forward |
| Red | F1 | Context action |
| Green | F2 / I | Playback information |
| Yellow | F3 / O | Playback settings |
| Blue | F4 / W | Watch Together controls |

During playback, Up reveals the timeline, moves from playback buttons back to the timeline, or hides the controls when the timeline is already focused. Playback information stays visible until explicitly dismissed. Down focuses playback controls. Left/Right on the timeline move a seek preview; release commits the selected position. In menus the same keys navigate choices. Back cancels a pending preview. A missing key release leaves the preview pending; Back cancels it. No inactivity timer initiates playback seeking.

On Linux, open Settings → Interface → Desktop display to switch between fullscreen and windowed mode without restarting. This option is intentionally hidden on television builds.

## Home navigation

Back/Escape when it would exit Webzy opens a confirmation dialog. Cancel is initially focused; choose Exit with Right and OK, or press Back to dismiss. Normal Back navigation does not prompt.

Select the hamburger button at the top left with OK or click it with the mouse. Use Up/Down to move through destinations, OK to open one, or Back/Left/Right to close the drawer. From the collapsed hamburger, Down enters the content shelves. From the first card in a shelf, Left opens the drawer. Manage hidden shelves in Settings → Interface → Home recommendations. Home previews are informational; OK on the focused card opens details. The server name is hidden by default.

## Search and settings

On desktop, type or paste into Search, use Backspace to edit, Enter to submit/focus results, and Enter again to open a result. Escape returns to the prior screen. The virtual keyboard can be hidden in Settings → Interface → On-screen keyboard. On television, use the directional pad and OK to type with the virtual keyboard.

In Settings, Left focuses the category sidebar, Up/Down select a category, and Right or OK enters its options. Language preferences and Audio boost open a selection list. In Details, Down enters the first shelf and continues through Seasons/Episodes, Cast & Crew, Extras and Related titles; Up returns to the overview. OK on a person opens matching local titles. Playback buttons are icon-only except when focused; Yellow still opens the combined options menu.

## Libraries

Open Filters / sort with Yellow (F3) or click the button. Choose a sort order, watched status or server-provided genre; filters can be combined. Additional pages and artwork are prefetched while browsing.

In Discover, Yellow (F3) or Filters / Sort opens Type, Genre and Sort. Active filters display a continuous poster grid. Move Down to browse further pages; available catalog sections and recommendation pages load as the selection approaches the end. The grid stops when available provider pages are exhausted.

The Live TV navigation entry is hidden until the connected server reports a configured DVR. Availability is refreshed when returning to Home.

During Live TV playback, select Guide in the action row (desktop shortcut G) to browse with the active channel playing in the top-right preview. Back restores fullscreen; selecting another channel tunes it. Back during tuning or failed playback exits rather than leaving an unusable player. Use the normal Live TV screen for recording actions.

Settings → Audio → Allow app audio downmix toggles the local channel policy for subsequent playback. On TV, Off refuses multichannel downmix and disables local boost. On Linux, Off prefers the original layout; the audio device may still downmix. Green / I opens Info, including engine audio path and effective gain.

During VOD playback, open Subtitles → Subtitle timing. A compact overlay leaves video visible: Left/Right move focus between Earlier, Later, Reset and Done; OK activates the focused button, Back closes; pointer controls are also available. The current offset also appears in Info. Server-burned subtitles do not offer timing adjustment.

## Software updates

The bottom-left of Settings and the Software update header display the installed version, including any local Git commit/dirty suffix.

Settings → Account → Check for updates at startup toggles the saved preference (default On). A startup update prompt defaults to No. Select Yes to download, verify, install and request relaunch. Open Software update to check manually and receive the same Yes/No installation prompt, even if startup checks are disabled. Installation failures show an error. See [release instructions](releases.md#update-behavior).
