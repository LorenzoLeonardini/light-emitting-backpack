# Light Emitting Backpack (6232)

LEB (Light Emitting Backpack) is my attempt at bringing a project to 40C3, having fun with the eventphone system.

An Arduino ESP32 is connected to the eventphone SIP network over the congress WiFi, and is able to receive calls from any internal number. Upon receiving a call an LED light strip wrapping my backpack changes color based on the hash of the number of the caller, and the digits they send over the phone.

<center><img src="website/static/leb.webp" width="500" /></center>

This project is also an attempt at getting back to writing C code, and the quality of the codebase really reflects how long I haven't written any low-level code. There are also a bunch of edge cases, memory leaks, and the code needs a big refactor, but I ended up having less time than expected to work on this project.

LEB implements SIP, SDP, and RTP from scratch. This was needed because the official esp_sip_service does not support DTMF over SIP INFO requests.

The implementation does not follow the spec, but eventphone's server doesn't either, so it's fine :)
