# File move backend evidence

Run the portable fixture gate after building the dev preset:

```sh
ctest --preset dev --no-tests=error -R '^ulsp_18_move_fidelity$'
```

It checks behavior on the filesystem backing the test scratch directory, not on every filesystem the implementation can encounter. In a native Windows dev build, use `ctest --preset dev --no-tests=error -R '^engine_mcp_move_disk_test\.EngineMcpMoveDisk\.AFileThatAProcessWritesTo$'` to exercise a handle opened without delete sharing. The portable fault injection is not evidence that Windows passed.

## Survey host

The coordinator's resumed survey reported Linux ext4 for the checkout and `/tmp`, a non-writable `/boot/efi` vfat mount, no ReFS mount output, and neither `pwsh` nor `cmd.exe`. The editor did not repeat those probes. The prior check stopped at formatting, so this inventory establishes availability, not a move result. The mount-namespace denial below is historical evidence, not a probe repeated by the resumed survey:

| Scenario            | Availability check                                                 | Observed result                                                  |
| ------------------- | ------------------------------------------------------------------ | ---------------------------------------------------------------- |
| Linux ext4          | Checkout and scratch mount inventory                               | Available; no behavioral pass recorded by the survey.            |
| Bind mount          | Historical `unshare --user --map-root-user --mount -- true`        | Namespace creation denied previously; not repeated, no move run. |
| Windows junction    | `command -v pwsh; command -v cmd.exe`                              | No native Windows host in the survey; not run.                   |
| OneDrive            | Mount and Windows host inventory                                   | No OneDrive test location available; not run.                    |
| FAT                 | `findmnt -rn -t vfat -o TARGET,FSTYPE,FSROOT`; `test -w /boot/efi` | Only `/boot/efi`, not writable by the survey; not run.           |
| ReFS                | `findmnt -rn -t refs -o TARGET,FSTYPE,FSROOT`                      | No ReFS volume observed; not run.                                |
| Windows locked file | Same native-host requirement as junctions                          | Not run.                                                         |

A backend passes only when the result and the post-operation names, contents and identity are checked on that backend. An observed safe refusal is distinct from a successful move. An unavailable backend is neither.
