#pragma once

// Initialize once after the system clock, then feed on every main-loop pass.
// FeedWatchdog polls pending SPI work and schedules periodic watchdog feeds.
void InitializeWatchdog();
void FeedWatchdog();
