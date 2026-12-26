# Testing

| CTest label | What |
| --- | --- |
| `unit` | `tests/unit/`: the library, no media |
| `functional` | the `vvi` program end to end |

```
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L functional --output-on-failure
```

Every `add_test()` carries exactly one of these labels.
