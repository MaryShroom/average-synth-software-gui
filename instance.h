// Only one copy of the program at a time (they would share ~/AverageSynthSoftware/.unsaved.autosave).
#pragma once

bool instance_acquire();         // true: we are the only copy. false: another one is running, and it has been asked to come to the front
bool instance_raise_requested(); // the running copy calls this now and then: true once when a second copy asked for the window
