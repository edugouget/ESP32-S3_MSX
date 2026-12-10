# Local copy of ESP32_USB_Host_HID

Vendored from https://github.com/esp32beans/ESP32_USB_Host_HID
(commit e5cc02275155ddfa8a3d087a8094a865b5d07b17), Apache-2.0 (see LICENSE),
with these changes in `hid_host.c`, each marked `PATCH (USB-HID-To-BLE)`:

1. `in_xfer_done()` finds the interface by its IN transfer instead of by
   endpoint address (`get_interface_by_ep` -> `get_interface_by_xfer`). With
   two devices behind a hub using the same endpoint address (e.g. 0x81), the
   original lookup returned the wrong interface and the firmware aborted on
   `assert(get_hid_device_from_context(in_xfer) == iface->parent)`.
   A released interface's `in_xfer` is set to NULL so a freed transfer
   pointer can't match a later allocation.
2. The report descriptor can be requested while the interface is still Idle
   (not claimed). It is a control transfer on EP0 and costs no host channel,
   so the bridge reads it first and only opens interfaces it can use.
3. `hid_host_device_close()` also frees the report descriptor of an interface
   that was never opened, avoiding a leak on detach after change 2.
4. (ESP32-S3 Writerdeck) `hid_host_device_get_usb_handle()` returns the
   `usb_device_handle_t` that owns an interface, so the application can read
   VID/PID and the product string with the regular `usb_host` API.
