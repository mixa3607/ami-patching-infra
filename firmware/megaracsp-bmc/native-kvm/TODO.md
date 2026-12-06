# Native KVM Backlog

## P0

- [ ] Bind native KVM to the management network and add HTTPS before exposing it outside the management VLAN.

## P2

- [ ] Add a link to the stock BMC Firmware Update UI. Do not reimplement upload or flashing.

## Complete

- [x] Deploy `/conf/native-kvm.users` with mode `0600` and enable Basic Auth.
- [x] Add clipboard size, replacement/skipped-character, and HID delivery status.
- [x] Add a POST-code history panel with raw snoop history and known AMI decode labels.
- [x] Add connection state, frame rate, and JPEG-size indicators.
- [x] Host power controls and `adviserd` HID handoff across restarts.
