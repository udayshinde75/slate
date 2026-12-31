# `src/buffer/replacer/replacer.cpp`

**Why it exists.** Creates a policy by name, so that the pool need not know the classes.

| Function | Defined | What it does |
|---|---|---|
| `ReplacerPolicyName` | [replacer.cpp:9–16](../../../../../../src/buffer/replacer/replacer.cpp#L9) | A policy as text. |
| `MakeReplacer` | [replacer.cpp:18–28](../../../../../../src/buffer/replacer/replacer.cpp#L18) | Builds one. An unknown value gives null, which the pool would not notice until first use. |
