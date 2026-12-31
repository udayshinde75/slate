# `tests/unit/storage/tuple_test.cpp`

**What it checks.** Rows as bytes. [Source](../../../../../../tests/unit/storage/tuple_test.cpp)

**How.** All types, `NULL`s, random bytes.

**What it does not catch.** A schema wider than 65,535 bytes (R-3).

11 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [22](../../../../../../tests/unit/storage/tuple_test.cpp#L22) | `RID` | `EncodesAndCompares` |  |
| [36](../../../../../../tests/unit/storage/tuple_test.cpp#L36) | `TupleHeader` | `ReservedMvccFieldsRoundTrip` | The MVCC fields are reserved in phase 3 and used in phase 12. They must round-trip now so that reserving them is actually load-bearing. |
| [52](../../../../../../tests/unit/storage/tuple_test.cpp#L52) | `Tuple` | `RoundTripsEveryFixedType` |  |
| [84](../../../../../../tests/unit/storage/tuple_test.cpp#L84) | `Tuple` | `RoundTripsVariableLengthIncludingEmptyAndEmbeddedNuls` |  |
| [111](../../../../../../tests/unit/storage/tuple_test.cpp#L111) | `Tuple` | `NullVariableLengthColumnDoesNotShiftLaterColumns` | A NULL variable-length column still occupies an offset-array entry. Getting this wrong silently corrupts every column after it. |
| [133](../../../../../../tests/unit/storage/tuple_test.cpp#L133) | `Tuple` | `NullsRoundTripForEveryType` |  |
| [152](../../../../../../tests/unit/storage/tuple_test.cpp#L152) | `Tuple` | `EnforcesNotNullAndVarcharLength` |  |
| [176](../../../../../../tests/unit/storage/tuple_test.cpp#L176) | `TupleValidate` | `RejectsTruncatedAndInconsistentEncodings` | Validate() is the gate that makes decoding untrusted page bytes safe. |
| [198](../../../../../../tests/unit/storage/tuple_test.cpp#L198) | `TupleValidate` | `SurvivesRandomBytes` | Every byte string must either be rejected or decoded without crashing. This is the property that fuzzing the page decoder relies on. |
| [220](../../../../../../tests/unit/storage/tuple_test.cpp#L220) | `Schema` | `ComputesLayoutAndRejectsBadDefinitions` |  |
| [243](../../../../../../tests/unit/storage/tuple_test.cpp#L243) | `Value` | `ThreeValuedComparison` |  |
