#pragma once

// Internal hooks supplied by the selected ECU implementation.
void InitializeExternalWatchdog();
void PollExternalWatchdog();
void FeedExternalWatchdog();
