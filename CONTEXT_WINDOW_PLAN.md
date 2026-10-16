# Context Window Management - Implementation Plan

## Goal
Add context window management with multiple strategies selectable in the options menu.

## Requirements
1. Three strategies:
   - `middle-out`: Delete middle 50% of conversation (keeps start + end)
   - `truncate`: Delete oldest first until fits (FIFO, keeps newest history)
   - `default_`: Delete equal from start and middle (balanced approach)

2. Framework for tools to pin data behind the most recent prompt

3. Configuration in AgentConfig for:
   - max_tokens: Maximum token budget
   - strategy: Which truncation method to use
   - enable_pinned_context: Enable tool-based pinning

## Implementation Steps

### Phase 1: Core Infrastructure ✅
- Add ContextWindowStrategy enum to agent.hpp
- Add ContextConfig struct to agent.hpp  
- Add AgentConfig extension (max_tokens, context_strategy)
- Add core header file for context module

### Phase 2: Truncation Logic
- Implement truncate_messages() with all 3 strategies
- Implement estimate_tokens() for token counting
- Implement inject_pinned_data() for context pinning

### Phase 3: Integration
- Wire into Agent::run() to call truncate_message() automatically
- Add context window monitoring to TUI options menu
- Implement dynamic strategy switching

### Phase 4: Testing
- Add tests for truncation strategies
- Test token estimation accuracy
- Test pinned data preservation through truncation

## Current State

### Phase 1: Incomplete
- Headers not yet added
- AgentConfig partially modified

### Phase 2-4: Pending
