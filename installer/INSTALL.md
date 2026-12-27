# DriveStats R5.4 installation

The R5.4 update archive contains the five files changed since R5.2. Keep the service, main plugin, XML, text archive and image archive together. Compared with R5.3 only the service and main plugin changed. The full installation procedure below uses the complete package for a new head unit.

Open BMW X-Ray to check the xDrive tile. It appears only on a recognized controller. When parked, a zero request can give a valid Nm reading with dashes for the percentage. A request-only controller displays REQUESTED. The xDrive monitor makes no changes to the transfer case. Compatibility beyond the simulated controller replies needs checking on each vehicle.

Open the DPF screen to verify the menu without requesting regeneration. The filter button is available for supported diesels. Back cancels the confirmation. A second press within the confirmation window requests a persistent engine controller change. On D94BX7A0 this can set modeled soot to 33 g. Use only for an appropriate service operation after diagnosis. The car decides when regeneration can start.

Use this folder on the PC. Keep nbt_drivestats_installer.py, requirements.txt and the entire payload folder together after extraction. The payload includes the plugin, loader, service, all menu resources, startup files, legacy probe and the full bmw-dtc.bin fault dictionary.

## Before installation

- Use a compatible original BMW NBT with iDrive 4, the expected QNX x86 libraries and writable plugin storage. Compatibility with NBT EVO, CIC, EntryNav and MGU is unverified.
- Use an authorized SSH account with write access to the head unit. The installer does not enable SSH. No password, vehicle backup, pairing record or car-specific settings are included.
- Keep the vehicle parked with stable power. Connect the PC by ENET. Verify the target head unit address for this car. The address shown initially by the installer is an example. Use a trusted direct connection because this installer accepts the presented host key.
- If updating an existing installation, confirm that the selected slot is the running slot. If they differ, resolve the existing fallback before installing. The installer writes to the slot opposite the selected one.

## Install

1. On a PC with Python 3.10 or later and Tk, open PowerShell in this folder. Install the Python dependency if needed. This first step may use the Internet.
2. Launch the installer.

```powershell
python -m pip install -r requirements.txt
python nbt_drivestats_installer.py
```

3. Enter the head unit's IP address and SSH credentials, then click **Install** once. Leave the installer and connection open until the upload finishes. The legacy N47/N57 probe is optional and is separate from automatic detection.
4. Restart the NBT manually. Open **Vehicle information → Drive Stats**. Leave the head unit operating normally for at least two minutes after the plugin loads so it can mark the new slot as proven.
5. Check readings while parked. Fault reading and clearing are separate actions. Clearing faults is unnecessary for verifying installation.

The installer targets the DriveStats plugin and its own runtime slots only. It does not reboot the head unit or install CarPlay. Keep the fault dictionary and program files from the same package together. After installation, live controller detection and fault lookup work without a PC.

## Removal

**Uninstall** removes the DriveStats plugin and its runtime directory, including stored history and settings. Restart the head unit manually afterward. If the plugin cannot load, the existing loader also supports an empty disable_drivestats.txt file at the root of a recognized USB drive during startup.
