# MCP module

Lets AI assistants operate Audacity through the [Model Context Protocol](https://modelcontextprotocol.io).

    MCP client  <- stdio ->  audacity-mcp (bridge)  <- local pipe ->  Audacity (this module)

* `bridge/` builds `audacity-mcp`, the program that MCP clients start. It answers the handshake and the tool
  list itself, starts Audacity when a tool is called, and forwards the calls.
* `internal/mcpserver` accepts the bridge on a local pipe that only the same user can open. There is no network port.
* `internal/mcpsession` carries out the tools, one session per project window.
* `internal/mcpinteractive` stands in front of `IInteractive`, so that questions and file dialogs raised by a tool
  are answered by the client instead of blocking. Unanswered ones are shown to the user after three minutes.
* `internal/mcpui` lists controls, takes screenshots and sends mouse and keyboard events. It does not move the
  real mouse pointer. User interfaces that plug-ins draw themselves (VST) are not part of screenshots.
* `internal/recordingpanel` is a window that leads a speaker through a list of lines. The speaker starts and stops the
  recordings without the client, which gets the takes and works on them in the pauses.
* `internal/au3/originalguard` protects recorded and imported audio, see below.
* `resources/tools.json` describes the tools.

## Protection of original audio

Before a tool changes audio for the first time, the unchanged audio is kept as a muted track "Original – ..." in the
same undo step. Afterwards, whatever a tool did (including simulated clicks), the module compares the audio and puts
an original back that was changed or removed. The marks are stored in the project file. Originals are taken out of
selections and exports. Imported source files cannot be overwritten, and unsaved projects with audio that exists
nowhere else cannot be discarded by a tool. The user is not restricted by any of this.

## Setting

`mcp/enabled` (default on) switches the pipe on and off. Tools cannot change it.
