#pragma once
/* VITA_PERF_TEXT (test builds): one "mem" line in startup.jsonl with the free
 * graphics, ordinary and physically contiguous memory. */
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
void perf_mem_event(const char *at);
#endif
