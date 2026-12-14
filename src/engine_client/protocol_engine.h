#pragma once

/// Whether this process is the headless protocol engine `cataclysm-bn-mcp`. Each frontend defines
/// it, and only the headless frontend returns true.
auto protocol_engine() -> bool;
