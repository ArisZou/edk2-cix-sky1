# Orange Pi 6 Plus (CIX Sky1) UEFI Menu Tree

Generated from the FormSets actually compiled into the Orange Pi 6 Plus build
(`Platform/CIX/Sky1/OPI6Plus/OPI6Plus.dsc`). No firmware source was modified.

## Build / source resolution notes

* `PACKAGES_PATH` order (from `scripts/build.py`) is:
  `edk2-project : edk2 : edk2-platforms : edk2-non-osi : edk2-platforms/Silicon/Intel`.
  Therefore `Platform/CIX/Sky1/Drivers/SetupManagerDxe` resolves to the
  `edk2-project/` copy, while `Library/DeviceManagerUiLib` and
  `Drivers/SeConfigUpdateDxe` resolve to the `edk2-platforms/` copies.
* Relevant OPI6Plus build defines:
  * `TOKEN_SETUP_SUPPORT = TRUE` (CIX System Manager + CIX Device Manager UI)
  * `SECURE_BOOT_ENABLE = TRUE` (Secure Boot Configuration FormSet)
  * `SE_CONFIG_UPDATE_SUPPORT = TRUE` (private SE Configuration FormSet)
  * `TOKEN_CONSOLE_PREF_SUPPORT = FALSE`, `TOKEN_RAM_DISK_SUPPORT = FALSE`,
    `DTPM_SUPPORT = FALSE`, `FTPM_SUPPORT = FALSE`
    (those FormSets are not in the image)
  * `ACPI_BOOT_ENABLE = 1`, `VFRPP_FLAGS` includes `-DPCIE_RP0_X4_SLOT`
* PCD overrides affecting the menu defaults:
  `PcdSystemTableSelect = 0x00` (ACPI mode), `PcdSocWatchdogTimer = 0x01`,
  `PcdI2cCtrlEn = 0xF7`, `PcdNetworkStackSupport = FALSE`,
  `PcdPcieRootPort0/1LaneNum = 0x02` (x4), `PcdIspCamera0..3Power = 0x00`,
  `PcdUsb* = TRUE`, `PcdPcieRootPort*Enable = TRUE`,
  `PcdPcieRootPort*MaxSpeed = 0x03` (Gen4).

### FormSets in the OPI6Plus image

| FormSet title | Source `.vfr` | Class GUID | Listed from |
|---|---|---|---|
| Front Page | `edk2/MdeModulePkg/Application/UiApp/FrontPageVfr.Vfr` | itself (`gEfiIfrFrontPageGuid` form-set GUID `9e0c30bc-...`) | UiApp boot menu |
| Boot Manager | `edk2/MdeModulePkg/Library/BootManagerUiLib/BootManagerVfr.Vfr` | `gEfiIfrFrontPageGuid` | Front Page third-party list |
| Boot Maintenance Manager | `edk2/MdeModulePkg/Library/BootMaintenanceManagerUiLib/BootMaintenanceManager.vfr` | `gEfiIfrFrontPageGuid` | Front Page third-party list |
| Advanced (Device Manager) | `edk2-platforms/Platform/CIX/Sky1/Library/DeviceManagerUiLib/DeviceManagerVfr.Vfr` | `gEfiIfrFrontPageGuid` | Front Page third-party list |
| CIX System Manager | `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/SetupManagerVfr.Vfr` (+ `.hfr` includes) | `gEfiIfrFrontPageGuid` | Front Page third-party list |
| SE Configuration | `edk2-platforms/Platform/CIX/Sky1/Drivers/SeConfigUpdateDxe/SeConfigUpdateHii.vfr` | `gCixPrivateSetupFormsetGuid` | dynamically inserted into CIX System Manager |
| Secure Boot Configuration | `edk2/SecurityPkg/VariableAuthenticated/SecureBootConfigDxe/SecureBootConfig.vfr` | `EFI_HII_PLATFORM_SETUP_FORMSET_GUID` | Advanced (Device Manager) |
| Boot Discovery Policy | `edk2/MdeModulePkg/Library/BootDiscoveryPolicyUiLib/BootDiscoveryPolicyUiLibVfr.Vfr` | `EFI_IFR_BOOT_MAINTENANCE_GUID` | Boot Maintenance Manager third-party list |
| IPv4 Network Configuration | `edk2/NetworkPkg/Ip4Dxe/Ip4Config2.vfr` | `EFI_HII_PLATFORM_SETUP_FORMSET_GUID` | Advanced / Network Device List |
| IPv6 Network Configuration | `edk2/NetworkPkg/Ip6Dxe/Ip6Config.vfr` | `EFI_HII_PLATFORM_SETUP_FORMSET_GUID` | Advanced / Network Device List |
| HTTP Boot Configuration | `edk2/NetworkPkg/HttpBootDxe/HttpBootConfigVfr.vfr` | `EFI_HII_PLATFORM_SETUP_FORMSET_GUID` | Advanced / Network Device List |
| VLAN Configuration | `edk2/NetworkPkg/VlanConfigDxe/VlanConfig.vfr` | `EFI_HII_PLATFORM_SETUP_FORMSET_GUID` | Advanced / Network Device List |
| File Explorer (internal) | `edk2/MdeModulePkg/Library/FileExplorerLib/FileExplorerVfr.vfr` | its own GUID | opened by Boot From File / Enroll ... Using File |

## Annotation legend

* `[submenu]` = `goto` to another Form/FormSet, `[checkbox]`, `[oneof]`,
  `[numeric]`, `[action]` = interactive `text` with a callback key,
  `[text]` = read-only text, `[string]`, `[date]`, `[time]`.
* `(default X)` is the value in the VFR default or the effective OPI6Plus PCD
  default.
* Visibility markers:
  * `[SUPPRESSIF cond] ... [ENDIF]` - child items are **HIDDEN** when `cond`
    is true. `suppressif FALSE` is noted as **ALWAYS VISIBLE**.
  * `[GRAYOUTIF cond] ... [ENDIF]` - child items are **GRAYED OUT** when
    `cond` is true. `grayoutif TRUE` is noted as **LOCKED/GRAYED**.
  * `suppressif NOT cond` blocks note **VISIBLE ONLY WHEN** the positive
    condition holds.
  * `disableif` in Secure Boot is noted as **DISABLED WHEN**.
* Unless stated otherwise, options with `RESET_REQUIRED` require a reboot.

---

## 1. High-level routing (Mermaid)

```mermaid
flowchart TD
    FP["Front Page (UiApp)<br/>Select Language / Continue / Reset"]

    FP --> ADV["Advanced<br/>(CIX DeviceManagerUiLib)"]
    FP --> CIX["CIX System Manager<br/>(SetupManagerDxe)"]
    FP --> BM["Boot Manager<br/>(BootManagerUiLib)"]
    FP --> BMM["Boot Maintenance Manager<br/>(BootMaintenanceManagerUiLib)"]

    ADV --> SB["Secure Boot Configuration<br/>(SecureBootConfigDxe)"]
    ADV --> NDL["Network Device List (dynamic)<br/>per-MAC grouping"]
    NDL --> NET["IPv4 / IPv6 / HTTP Boot / VLAN<br/>Configuration Formsets (per NIC)"]

    CIX --> HWI["Hardware Information (form 0x04)"]
    CIX --> SOC["Soc Configuration (form 0x02)"]
    CIX --> PLAT["Platform Configuration (form 0x05)"]
    CIX --> SE["SE Configuration (form 0x500)<br/>dynamic private FormSet"]

    SOC --> CPU["CPU Configuration (0x14)"]
    SOC --> MEM["Memory Configuration (0x10)"]
    SOC --> PCIE["PCIE Configuration (0x11)"]
    SOC --> USB["USB Configuration (0x12)"]
    SOC --> I2C["I2C Configuration (0x13)"]
    SOC --> GMAC["GMAC Configuration (0x15)"]
    PCIE --> RP["Root Port forms 0x100..0x104"]

    PLAT --> FAN["Fan: EC Fan Mode + Manual Fan Duty"]
    PLAT --> PWR["Device Power Control (0x311)"]
    PLAT --> CLK["Clock Gating Control (0x312)"]
    PLAT --> VOLT["Voltage Rail Overrides mV (0x313)"]
    PLAT --> PMCF["Overclock & Power Tuning PMCF SPI (0x314)"]

    BM --> BOOTOPT["Dynamic action list<br/>one entry per visible boot option"]

    BMM --> BOPT["Boot Options (0x1014)"]
    BMM --> DOPT["Driver Options (0x1015)"]
    BMM --> CONOPT["Console Options (0x1008)"]
    BMM --> BFF["Boot From File<br/>(opens File Explorer)"]
    BMM --> BDP["Boot Discovery Policy<br/>(separate FormSet)"]
    BMM --> BNEXT["Boot Next Value (dynamic oneof)"]
    BMM --> TO["Auto Boot Time-out (numeric 0..65535)"]
```

---

## 2. Full ASCII Menu Tree

### A. Front Page FormSet

* Source VFR: `edk2/MdeModulePkg/Application/UiApp/FrontPageVfr.Vfr`
* Strings: `edk2/MdeModulePkg/Application/UiApp/FrontPageStrings.uni`
* Code: `edk2/MdeModulePkg/Application/UiApp/FrontPage.c`,
  `FrontPageCustomizedUi.c`, `FrontPageCustomizedUiSupport.c`
* FormSet: `Front Page`, GUID `9e0c30bc-3f06-4ba6-8288-09179b855dbe`,
  class GUID = itself (UiApp is `PcdBootManagerMenuFile`)

```text
Front Page  [FormSet, classguid=gEfiIfrFrontPageGuid]
`-- [Form 0x1000] "Front Page"
    |-- [text/banner] line 1: computer model (filled at runtime by FrontPage.c)
    |-- [text/banner] line 2 left: CPU model; line 2 right: CPU speed
    |-- [text/banner] line 3 left: BIOS version; line 3 right: memory size
    |-- [text/banner] line 4 left/right: customizable banner strings
    |-- [text/banner] line 5 left/right: customizable banner (line 5 left shows warning if test key used)
    |-- [label] LABEL_FRONTPAGE_INFORMATION (dynamically populated by UiCustomizeFrontPage)
    |   |-- [oneof] Select Language (questionid 0x1002)
    |   |     options: runtime list from PlatformLangCodes (pcd)
    |   |-- [text] blank line
    |   |-- [submenu] dynamic third-party FormSet list (FormSets whose classguid = gEfiIfrFrontPageGuid):
    |   |     +-- "Advanced"                 -> DeviceManagerUiLib FormSet (FormSet title STR_EDKII_MENU_TITLE)
    |   |     +-- "CIX System Manager"       -> SetupManagerDxe FormSet
    |   |     +-- "Boot Manager"             -> BootManagerUiLib FormSet
    |   |     `-- "Boot Maintenance Manager" -> BootMaintenanceManagerUiLib FormSet
    |   |     (order is HII database enumeration order; these 4 are the matching built FormSets)
    |   |-- [text] blank line
    |   |-- [action] Continue (questionid 0x1000, flags INTERACTIVE) -> exit Front Page / continue boot
    |   `-- [action] Reset    (questionid 0x1001, flags INTERACTIVE) -> cold reset
    `-- [label] LABEL_END
```

---

### B. Device Manager / "Advanced" FormSet

* Source VFR: `edk2-platforms/Platform/CIX/Sky1/Library/DeviceManagerUiLib/DeviceManagerVfr.Vfr`
* Strings: `edk2-platforms/Platform/CIX/Sky1/Library/DeviceManagerUiLib/DeviceManagerStrings.uni`
  (title is `Advanced`, help is `This selection will take you to the Advanced Configuration`)
* Code: `edk2-platforms/Platform/CIX/Sky1/Library/DeviceManagerUiLib/DeviceManager.c`
* FormSet: `Advanced`, GUID `3ebfa8e6-511d-4b5b-a95f-fb38260f1c27`,
  class GUID = `gEfiIfrFrontPageGuid`

```text
Advanced (DeviceManagerUiLib)  [FormSet]
`-- [Form 0x1000] "Advanced"
    |-- [label] LABEL_DEVICES_LIST (dynamically populated by CreateDeviceManagerForm)
    |   |   Rule: scan every HII FormSet whose classguid = gEfiHiiPlatformSetupFormsetGuid.
    |   |   - If the HII handle is MAC-bound (MAC device path on the driver handle or a
    |   |     controller's child handle), collapse all such handles into one
    |   |     [submenu] "Network Device List" (Form 0x1001).
    |   |   - Otherwise add [submenu] "<FormSet title>" -> that FormSet.
    |   |   Matches in OPI6Plus build:
    |   |     +-- Secure Boot Configuration (always; expanded in B.1)
    |   |     +-- NetworkPkg per-NIC formsets when network interfaces exist
    |   |         (IPv4 Network Configuration, IPv6 Network Configuration,
    |   |          HTTP Boot Configuration, VLAN Configuration; expanded in B.2)
    |   |   Not built/absent in OPI6Plus:
    |   |     - TCG2 Configuration (DTPM_SUPPORT=FALSE, FTPM_SUPPORT=FALSE)
    |   |     - RAM Disk Configuration (TOKEN_RAM_DISK_SUPPORT=FALSE)
    |   |     - Console Preferences (TOKEN_CONSOLE_PREF_SUPPORT=FALSE)
    |-- [label] LABEL_END
    |-- subtitle blank / subtitle blank / "Press ESC to exit."
    `-- endform
`-- [Form 0x1001] "Network Device List" (shown only when network HII handles exist)
    |-- subtitle "Network Device List"
    |-- [label] LABEL_NETWORK_DEVICE_LIST_ID
    |   `-- dynamic [submenu] "<MAC address>" -> Form 0x1002 (one per unique MAC/VLAN string)
    `-- [label] LABEL_END
`-- [Form 0x1002] "Network Device <MAC>" (title built dynamically, help = "Network Device")
    |-- subtitle "Network Device"
    |-- [label] LABEL_NETWORK_DEVICE_ID
    |   `-- dynamic [submenu] for each matching FormSet bound to that MAC
    |       (Secure Boot is not MAC-bound; network forms are IPv4/IPv6/HTTP/VLAN)
    `-- [label] LABEL_END
```

#### B.1 Secure Boot Configuration FormSet

* Source VFR: `edk2/SecurityPkg/VariableAuthenticated/SecureBootConfigDxe/SecureBootConfig.vfr`
* Strings: `edk2/SecurityPkg/VariableAuthenticated/SecureBootConfigDxe/SecureBootConfigStrings.uni`
* Code: `edk2/SecurityPkg/VariableAuthenticated/SecureBootConfigDxe/SecureBootConfigImpl.c`
  (plus `SecureBootConfigFileExplorer.c`, `SecureBootConfigMisc.c`)
* FormSet: `Secure Boot Configuration`, GUID `5daf50a5-ea81-4de2-8f9b-cabda9cf5c14`,
  class GUID = `EFI_HII_PLATFORM_SETUP_FORMSET_GUID`

```text
Secure Boot Configuration  [FormSet]
`-- [Form 0x01] "Secure Boot Configuration"
    |-- [text] "Current Secure Boot State" (dynamic content from callback)
    |-- [GRAYOUTIF HideSecureBoot == 1 OR PhysicalPresent != 1]
    |   `-- [checkbox] Attempt Secure Boot (var SECUREBOOT_CONFIGURATION.AttemptSecureBoot,
    |                   questionid KEY_SECURE_BOOT_ENABLE, flags INTERACTIVE | RESET_REQUIRED)
    |-- [ENDIF]
    |-- [oneof] Secure Boot Mode (name SecureBootMode, questionid KEY_SECURE_BOOT_MODE)
    |     options: Standard Mode (0, default), Custom Mode (1)
    |-- [SUPPRESSIF questionref(SecureBootMode) == Standard Mode]
    |   `-- [GRAYOUTIF PhysicalPresent != 1]
    |       `-- [submenu] Custom Secure Boot Options -> Form 0x02
    |-- [ENDIF]
    |-- [action] Reset Secure Boot Keys (key KEY_SECURE_BOOT_RESET_TO_DEFAULT, flags INTERACTIVE)
    |-- subtitle "TPM" (working-tree addition)
    |-- [text] "TPM Device"          (dynamic content, filled on form open)
    |-- [text] "TPM Vendor"          (dynamic content)
    |-- [text] "TPM Firmware"        (dynamic content)
    `-- [text] "Active PCR Banks"    (dynamic content)

`-- [Form 0x02] "Custom Secure Boot Options"
    |-- [submenu] PK Options  -> Form 0x03
    |-- [submenu] KEK Options -> Form 0x04
    |-- [submenu] DB Options  -> Form 0x05
    |-- [submenu] DBX Options -> Form 0x06
    `-- [submenu] DBT Options -> Form 0x14

`-- [Form 0x03] "PK Options"
    |-- [GRAYOUTIF HasPk == 1]
    |   `-- [submenu] Enroll PK -> Form 0x07
    |-- [ENDIF]
    `-- [GRAYOUTIF HideSecureBoot == 1]
        |-- [checkbox] Delete Pk (var DeletePk, INTERACTIVE | RESET_REQUIRED)
        `-- [ENDIF]

`-- [Form 0x07] "Enroll PK"
    |-- [submenu] Enroll PK Using File (self-goto, key FORMID_ENROLL_PK_FORM -> opens File Explorer)
    |-- [label] dynamic PK file entries
    |-- [action] Commit Changes and Exit  (KEY_VALUE_SAVE_AND_EXIT_PK)
    `-- [action] Discard Changes and Exit (KEY_VALUE_NO_SAVE_AND_EXIT_PK)

`-- [Form 0x04] "KEK Options"
    |-- [submenu] Enroll KEK -> Form 0x09
    `-- [submenu] Delete KEK -> Form 0x0A

`-- [Form 0x09] "Enroll KEK"
    |-- [submenu] Enroll KEK using File (self-goto -> File Explorer)
    |-- [label] dynamic KEK entries
    |-- [string] Signature GUID (size 36, key KEY_SECURE_BOOT_KEK_GUID)
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x0A] "Delete KEK"
    |-- [label] LABEL_KEK_DELETE
    `-- dynamic [checkbox] per enrolled KEK entry (DELETE KEK)

`-- [Form 0x05] "DB Options"
    |-- [submenu] Enroll Signature -> Form 0x0B
    `-- [submenu] Delete Signature -> Form 0x0C

`-- [Form 0x06] "DBX Options"
    |-- [submenu] Enroll Signature -> Form 0x0D
    `-- [submenu] Delete Signature -> Form 0x17

`-- [Form 0x14] "DBT Options"
    |-- [submenu] Enroll Signature -> Form 0x15
    `-- [submenu] Delete Signature -> Form 0x16

`-- [Form 0x0C] "Delete Signature" (DB)
    |-- [label] LABEL_DB_DELETE
    `-- dynamic [checkbox] per DB signature entry

`-- [Form 0x17] "Delete Signature List Form"
    |-- [GRAYOUTIF ListCount == 0]
    |   `-- [submenu] Delete All Signature List (dynamic goto, key KEY_SECURE_BOOT_DELETE_ALL_LIST)
    |-- [ENDIF]
    |-- [label] LABEL_SIGNATURE_LIST_START
    `-- dynamic [submenu] entries "Signature List, Entry-<n>" -> Form 0x18

`-- [Form 0x18] "Delete Signature Data Form"
    |-- [submenu] Delete All Signature Data (key KEY_SECURE_BOOT_DELETE_ALL_DATA)
    |-- [GRAYOUTIF CheckedDataCount == 0]
    |   `-- [submenu] Delete Checked Signature Data (key KEY_SECURE_BOOT_DELETE_CHECK_DATA)
    |-- [ENDIF]
    |-- [label] LABEL_SIGNATURE_DATA_START
    `-- dynamic [checkbox] entries "Signature Data, Entry-<n>"

`-- [Form 0x16] "Delete Signature" (DBT)
    |-- [label] LABEL_DBT_DELETE
    `-- dynamic [checkbox] per DBT signature entry

`-- [Form 0x0B] "Enroll Signature" (DB)
    |-- [submenu] Enroll Signature Using File (self-goto -> File Explorer)
    |-- [label] dynamic DB signature entries
    |-- [string] Signature GUID (size 36, key KEY_SECURE_BOOT_SIGNATURE_GUID_DB)
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x0D] "Enroll Signature" (DBX)
    |-- [submenu] Enroll Signature Using File (self-goto -> File Explorer)
    |-- [label] dynamic DBX signature entries
    |-- [GRAYOUTIF FileEnrollType == 3]
    |   `-- [string] Signature GUID (size 36, key KEY_SECURE_BOOT_SIGNATURE_GUID_DBX)
    |-- [ENDIF]
    |-- [DISABLEIF FileEnrollType != 1]
    |   `-- [oneof] Signature Format (var CertificateFormat, key X509SignatureFormatInDbx)
    |         options: X509 CERT SHA256 (1, default), X509 CERT SHA384 (2),
    |                  X509 CERT SHA512 (3), X509 CERT (4)
    |-- [ENDIF]
    |-- [DISABLEIF FileEnrollType != 2]
    |   `-- [text] Signature Format: "PE Image SHA256"
    |-- [ENDIF]
    |-- [DISABLEIF FileEnrollType != 3]
    |   `-- [text] Signature Format: "VARIABLE_AUTHENTICATION_2"
    |-- [ENDIF]
    |-- [SUPPRESSIF CertificateFormat == 4]
    |   |-- [checkbox] Always Revocation (var AlwaysRevocation, INTERACTIVE)
    |   |-- [SUPPRESSIF AlwaysRevocation == 1]
    |   |   |-- [date] Revocation Date
    |   |   `-- [time] Revocation Time
    |   |-- [ENDIF]
    |-- [ENDIF]
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x15] "Enroll Signature" (DBT)
    |-- [submenu] Enroll Signature Using File (self-goto -> File Explorer)
    |-- [label] dynamic DBT signature entries
    |-- [string] Signature GUID (size 36, key KEY_SECURE_BOOT_SIGNATURE_GUID_DBT)
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit
```

#### B.2 NetworkPkg per-NIC FormSets (dynamic, under Advanced / Network Device List)

All are installed per network interface by `NetworkPkg` and have class GUID
`EFI_HII_PLATFORM_SETUP_FORMSET_GUID`; `DeviceManager.c` groups MAC-bound
handles under `Network Device List` and shows each FormSet as a submenu there.
Help strings are updated at runtime with the interface MAC address.

```text
IPv4 Network Configuration  [FormSet]
  Source VFR: edk2/NetworkPkg/Ip4Dxe/Ip4Config2.vfr
  Strings:    edk2/NetworkPkg/Ip4Dxe/Ip4DxeStrings.uni
`-- [Form 0x0001] (title string is empty; FormSet title "IPv4 Network Configuration")
    |-- [checkbox] Configured (var IP4_CONFIG2_IFR_NVDATA.Configure, key KEY_ENABLE, INTERACTIVE)
    |-- [SUPPRESSIF Configure == 0x00]
    |   `-- [checkbox] Enable DHCP (key KEY_DHCP_ENABLE, INTERACTIVE)
    |-- [ENDIF]
    |-- [SUPPRESSIF DhcpEnable == 0x01 OR Configure == 0x00]
    |   |-- [string] Local IP Address (key KEY_LOCAL_IP, len 7..15)
    |   |-- [string] Local NetMask  (key KEY_SUBNET_MASK, len 7..15)
    |   |-- [string] Local Gateway  (key KEY_GATE_WAY, len 7..15)
    |   `-- [string] Local DNS Servers (key KEY_DNS, len 7..255)
    |-- [ENDIF]
    `-- [action] Save Changes and Exit (key KEY_SAVE_CHANGES, INTERACTIVE)

IPv6 Network Configuration  [FormSet]
  Source VFR: edk2/NetworkPkg/Ip6Dxe/Ip6Config.vfr
  Strings:    edk2/NetworkPkg/Ip6Dxe/Ip6DxeStrings.uni
`-- [Form 0x0003] "IPv6 Current Setting"
    `-- [submenu] Enter Configuration Menu -> Form 0x0001 (key KEY_GET_CURRENT_SETTING, INTERACTIVE)
`-- [Form 0x0001] "IPv6 Current Setting"
    |-- [text] Interface Name / Interface Type / MAC address (dynamic content)
    |-- [text] Host addresses / Route Table / Gateway addresses / DNS addresses (dynamic)
    |-- [string] Interface ID (key KEY_INTERFACE_ID, len 1..23)
    |-- [numeric] DAD Transmit Count (min 0, max 10, step 0)
    |-- [oneof] Policy
    |     options: automatic (default), manual
    |-- [SUPPRESSIF Policy == automatic]
    |   `-- [submenu] Advanced Configuration -> Form 0x0002
    |-- [ENDIF]
    `-- [action] Save Changes and Exit (key KEY_SAVE_CHANGES, INTERACTIVE)
`-- [Form 0x0002] "Advanced Configuration"
    |-- [string] New IPv6 address       (key KEY_MANUAL_ADDRESS, len 2..255)
    |-- [string] New Gateway addresses  (key KEY_GATEWAY_ADDRESS, len 2..255)
    |-- [string] New DNS addresses      (key KEY_DNS_ADDRESS, len 2..255)
    |-- [action] Commit Changes and Exit  (key KEY_SAVE_CONFIG_CHANGES)
    `-- [action] Discard Changes and Exit (key KEY_IGNORE_CONFIG_CHANGES)

HTTP Boot Configuration  [FormSet]
  Source VFR: edk2/NetworkPkg/HttpBootDxe/HttpBootConfigVfr.vfr
  Strings:    edk2/NetworkPkg/HttpBootDxe/HttpBootConfigStrings.uni
`-- [Form 0x0001] "HTTP Boot Configuration"
    |-- [string] Input the description (default description string "UEFI HTTP")
    |-- [oneof] Internet Protocol
    |     options: IP4 (0, default), IP6 (1)
    `-- [string] Boot URI (key KEY_INITIATOR_URI, INTERACTIVE)

VLAN Configuration  [FormSet]  (one instance per NIC; title help includes MAC)
  Source VFR: edk2/NetworkPkg/VlanConfigDxe/VlanConfig.vfr
  Strings:    edk2/NetworkPkg/VlanConfigDxe/VlanConfigStrings.uni
`-- [Form 0x0002] "VLAN Configuration"
    `-- [submenu] Enter Configuration Menu -> Form 0x0001
                  (key VLAN_UPDATE_QUESTION_ID=0x3000, INTERACTIVE)
`-- [Form 0x0001] "VLAN Configuration"
    |-- subtitle "Create new VLAN"
    |-- [numeric] VLAN ID (min 0, max 4094)
    |-- [numeric] Priority (min 0, max 7)
    |-- [action] Add VLAN (key VLAN_ADD_QUESTION_ID=0x1000, INTERACTIVE)
    |-- subtitle "Configured VLAN List"
    |-- [label] LABEL_VLAN_LIST (dynamic list)
    `-- [action] Remove VLAN (key VLAN_REMOVE_QUESTION_ID=0x2000, INTERACTIVE)
```

#### B.3 File Explorer FormSet (internal helper, opened by choose-file actions)

* Source VFR: `edk2/MdeModulePkg/Library/FileExplorerLib/FileExplorerVfr.vfr`
* Strings: `edk2/MdeModulePkg/Library/FileExplorerLib/FileExplorerString.uni`
* Code: `edk2/MdeModulePkg/Library/FileExplorerLib/FileExplorer.c`
* FormSet: `File Explorer`, GUID `fe561596-e6bf-41a6-8376-c72b719874d0`,
  class GUID = itself (not listed on Front Page/Advanced; launched directly)

```text
File Explorer  [FormSet]
|-- [Form 0x1000] "File Explorer"
|   `-- [label] FORM_FILE_EXPLORER_ID (dynamic file/folder list)
|-- [Form 0x2000] "Create a new file"
|   |-- [string] File Name (min 2, max 20, key NEW_FILE_NAME_ID)
|   |-- [action] Create File and Exit  (key KEY_VALUE_CREATE_FILE_AND_EXIT)
|   `-- [action] Discard Create and Exit (key KEY_VALUE_NO_CREATE_FILE_AND_EXIT)
`-- [Form 0x3000] "Create a new folder"
    |-- [string] Folder Name (min 2, max 20, key NEW_FOLDER_NAME_ID)
    |-- [action] Create Folder and Exit (key KEY_VALUE_CREATE_FOLDER_AND_EXIT)
    `-- [action] Discard Create and Exit (key KEY_VALUE_NO_CREATE_FOLDER_AND_EXIT)
```

---

### C. Boot Manager FormSet

* Source VFR: `edk2/MdeModulePkg/Library/BootManagerUiLib/BootManagerVfr.Vfr`
* Strings: `edk2/MdeModulePkg/Library/BootManagerUiLib/BootManagerStrings.uni`
* Code: `edk2/MdeModulePkg/Library/BootManagerUiLib/BootManager.c`
* FormSet: `Boot Manager`, GUID `847bc3fe-b974-446d-9449-5ad5412e993b`,
  class GUID = `gEfiIfrFrontPageGuid`

```text
Boot Manager  [FormSet]
`-- [Form 0x1000] "Boot Manager"
    |-- subtitle "Boot Manager Menu"
    |-- [SUPPRESSIF TRUE -> hidden internal form-open trigger]
    |   `-- [text] invisible interactive text (key 0x1212; FORM_OPEN runs UpdateBootManager())
    |-- [ENDIF]
    |-- [label] LABEL_BOOT_OPTION .. LABEL_BOOT_OPTION_END
    |   `-- dynamic [action] list, rebuilt on form open:
    |       +-- one entry per visible Boot Manager load option (LOAD_OPTION_HIDDEN skipped)
    |       |     title = BootOption.Description; key = 1..N; help = "Device Path : <path>"
    |       |     selecting boots that option via EfiBootManagerBoot()
    |       `-- legacy boot options are grouped under dynamic subtitles
    |             (Floppy / Hard Drive / CD-ROM / PCMCIA / USB / Network / BEV)
    |-- subtitle "Boot Manager Menu"
    `-- subtitle "Use the <up> and <down> keys to choose a boot option, the <Enter> key to select a boot option, and the <Esc> key to exit the Boot Manager Menu."
```

---

### D. Boot Maintenance Manager FormSet

* Source VFR: `edk2/MdeModulePkg/Library/BootMaintenanceManagerUiLib/BootMaintenanceManager.vfr`
* Strings: `edk2/MdeModulePkg/Library/BootMaintenanceManagerUiLib/BootMaintenanceManagerStrings.uni`
* Code: `BootMaintenanceManagerCustomizedUi.c`, `BootMaintenanceManagerCustomizedUiSupport.c`,
  `UpdatePage.c`, `BootMaintenance.c`, `Data.c`, `BootOption.c`, `ConsoleOption.c`, `FormGuid.h`
* FormSet: `Boot Maintenance Manager`, GUID `642237c7-35d4-472d-8365-12e0ccf27a22`,
  class GUID = `gEfiIfrFrontPageGuid`

```text
Boot Maintenance Manager  [FormSet]
`-- [Form 0x1001] "Boot Maintenance Manager"
    |-- [SUPPRESSIF TRUE -> hidden internal form-open trigger]
    |   `-- [text] invisible interactive text (key KEY_VALUE_TRIGGER_FORM_OPEN_ACTION=0x1117;
    |               FORM_OPEN runs CustomizeMenus(), refreshes boot options and rebuilds menu)
    |-- [ENDIF]
    |-- [label] LABEL_FORM_MAIN_START .. LABEL_FORM_MAIN_END (dynamically filled by UiCustomizeBMMPage)
    |   |-- [submenu] Boot Options        -> Form 0x1014
    |   |-- [submenu] Driver Options      -> Form 0x1015
    |   |-- [submenu] Console Options     -> Form 0x1008
    |   |-- [submenu] Boot From File      (goto FORM_MAIN_ID with key KEY_VALUE_BOOT_FROM_FILE=0x110D, INTERACTIVE;
    |   |                                   callback ChooseFile(".efi", BootFromFile) -> File Explorer)
    |   |-- [submenu] Boot Discovery Policy -> Boot Discovery Policy FormSet (listed via BmmListThirdPartyDrivers)
    |   |-- [text] blank line
    |   |-- [oneof] Boot Next Value
    |   |     options: NONE (0x10000, default when BootNext is unset) + one option per boot option
    |   `-- [numeric] Auto Boot Time-out (range 0..65535, current value; help: 0 = no wait,
    |                   65535 = wait for key; flags EFI_IFR_FLAG_CALLBACK)
    `-- endform

`-- [Form 0x1014] "Boot Options"
    |-- [submenu] Go Back To Main Page -> Form 0x1001
    |-- [submenu] Add Boot Option      (self-goto 0x1014, flags INTERACTIVE, key FORM_BOOT_ADD_ID=0x1002;
    |                                   callback opens File Explorer, then Form 0x1002 is populated)
    |-- [submenu] Delete Boot Option   -> Form 0x1003 (flags INTERACTIVE, key FORM_BOOT_DEL_ID=0x1003)
    `-- [submenu] Change Boot Order    -> Form 0x1004 (flags INTERACTIVE, key FORM_BOOT_CHG_ID=0x1004)

`-- [Form 0x1002] "Modify Boot Option Description" (Add Boot Option flow)
    |-- dynamic subtitle: selected file name
    |-- [string] Input the description (questionid KEY_VALUE_BOOT_DESCRIPTION, min 6, max 75)
    |-- [string] Input Optional Data   (questionid KEY_VALUE_BOOT_OPTION, min 0, max 120)
    |-- [action] Commit Changes and Exit  (key KEY_VALUE_SAVE_AND_EXIT_BOOT)
    `-- [action] Discard Changes and Exit (key KEY_VALUE_NO_SAVE_AND_EXIT_BOOT)

`-- [Form 0x1003] "Delete Boot Option"
    |-- dynamic [checkbox] per non-legacy boot option (questionid BOOT_OPTION_DEL_QUESTION_ID + index)
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x1004] "Change Boot Order"
    |-- dynamic [ordered list] "Change the order" (max 100 entries, questionid BOOT_OPTION_ORDER_QUESTION_ID)
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x1015] "Driver Options"
    |-- [submenu] Go Back To Main Page -> Form 0x1001
    |-- [submenu] Add Driver Option     -> Form 0x1005 (flags INTERACTIVE, key FORM_DRV_ADD_ID=0x1005)
    |-- [submenu] Delete Driver Option  -> Form 0x1006 (flags INTERACTIVE, key FORM_DRV_DEL_ID=0x1006)
    `-- [submenu] Change Driver Order   -> Form 0x1007 (flags INTERACTIVE, key FORM_DRV_CHG_ID=0x1007)

`-- [Form 0x1005] "Add Driver Option"
    |-- [submenu] Go Back To Main Page -> Form 0x1001
    `-- [submenu] Add Driver Option Using File (self-goto 0x1015, flags INTERACTIVE,
                key FORM_DRV_ADD_FILE_ID=0x100E; callback ChooseFile(".efi",
                CreateDriverOptionFromFile) -> File Explorer, then Form 0x100E is populated)

`-- [Form 0x100E] "Modify Driver Option Description"
    |-- dynamic subtitle: selected file name
    |-- [string] Input the description (questionid KEY_VALUE_DRIVER_DESCRIPTION, min 6, max 75)
    |-- [string] Input Optional Data   (questionid KEY_VALUE_DRIVER_OPTION, min 0, max 120)
    |-- [checkbox] Load Option Reconnect (var ForceReconnect, flags CHECKBOX_DEFAULT, key 0)
    |-- [action] Commit Changes and Exit  (key KEY_VALUE_SAVE_AND_EXIT_DRIVER)
    `-- [action] Discard Changes and Exit (key KEY_VALUE_NO_SAVE_AND_EXIT_DRIVER)

`-- [Form 0x1006] "Delete Driver Option"
    |-- dynamic [checkbox] per driver option (questionid DRIVER_OPTION_DEL_QUESTION_ID + index)
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x1007] "Change Driver Order"
    |-- dynamic [ordered list] "Change the order" (max 100 entries, questionid DRIVER_OPTION_ORDER_QUESTION_ID)
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x1008] "Console Options"
    |-- [submenu] Go Back To Main Page -> Form 0x1001
    |-- [submenu] Console Input Device Select           -> Form 0x1009 (key FORM_CON_IN_ID=0x1009)
    |-- [submenu] Console Output Device Select          -> Form 0x100A (key FORM_CON_OUT_ID=0x100A)
    |-- [submenu] Console Standard Error Device Select  -> Form 0x100B (key FORM_CON_ERR_ID=0x100B)
    |-- [submenu] Console Output Mode Select            -> Form 0x1021 (key FORM_CON_MODE_ID=0x1021)
    `-- [submenu] COM Attribute Setup Page              -> Form 0x1017 (key FORM_CON_COM_ID=0x1017)

`-- [Form 0x1009] "Console Input Device Select"
    |-- dynamic [checkbox] per console input device and terminal (COM) device
    |-- active devices are checked by default (EFI_IFR_CHECKBOX_DEFAULT)
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x100A] "Console Output Device Select"
    |-- dynamic [checkbox] per console output device and terminal (COM) device
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x100B] "Console Standard Error Device Select"
    |-- dynamic [checkbox] per console error device and terminal (COM) device
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x1021] "Console Output Mode Select"
    |-- dynamic [oneof] Set Console Output Mode (questionid CON_MODE_QUESTION_ID,
    |                    flags RESET_REQUIRED)
    |     options: one per valid GOP/text mode, formatted "<columns> x <rows>"
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x1017] "COM Attribute Setup Page"
    |-- dynamic [submenu] per detected terminal device (e.g. COM1, COM2)
    |     key = TERMINAL_OPTION_OFFSET + index -> Form 0x1018
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- [Form 0x1018] "Set COM Attributes"
    |-- dynamic [oneof] Set COM Baud Rate (flags CALLBACK)
    |     options: 115200 (default), 57600, 38400, 19200, 9600, 7200, 4800, 3600,
    |              2400, 2000, 1800, 1200, 600, 300, 150, 134, 110, 75, 50
    |-- dynamic [oneof] Set COM Data Bits (flags CALLBACK)
    |     options: 5, 6, 7, 8 (default)
    |-- dynamic [oneof] Set COM Parity (flags CALLBACK)
    |     options: None (default), Even, Odd, Mark, Space
    |-- dynamic [oneof] Set COM Stop Bits (flags CALLBACK)
    |     options: One (default), One And A Half, Two
    |-- dynamic [oneof] Set COM Terminal Type (flags CALLBACK)
    |     options: PC_ANSI (default), VT_100, VT_100_PLUS, VT_UTF8, TTY_TERM,
    |              LINUX, XTERM_R6, VT_400, SCO
    |-- dynamic [oneof] Set COM Flow Control (flags CALLBACK)
    |     options: None (default), Hardware
    |-- [action] Commit Changes and Exit
    `-- [action] Discard Changes and Exit

`-- Label-only / dynamic-helper forms present in the VFR:
    |-- [Form 0x100C] "Add Boot Option" (file-seek helper)
    |-- [Form 0x100D] "Add Boot Option" (new-file seek helper)
    |-- [Form 0x100F] "Add Driver Option Using Handle" (dynamic handle list; callback-driven)
    |-- [Form 0x1010] "Modify Driver Option Description" (add-driver-from-handle details;
    |                 dynamic strings "Input the description" / "Input Optional Data",
    |                 checkbox "Load Option Reconnect", Commit/Discard)
    `-- (Form IDs 0x1011 Set Boot Next, 0x1012 Set Time Out, 0x1016 Set Memory Check
         and 0x1024 Boot From File are defined in FormGuid.h but have no VFR form in this
         build; Boot Next/timeout are hosted on the main form and Boot From File is callback-driven.)
```

#### D.1 Boot Discovery Policy FormSet (separate FormSet listed from BMM)

* Source VFR: `edk2/MdeModulePkg/Library/BootDiscoveryPolicyUiLib/BootDiscoveryPolicyUiLibVfr.Vfr`
* Strings: `edk2/MdeModulePkg/Library/BootDiscoveryPolicyUiLib/BootDiscoveryPolicyUiLibStrings.uni`
* Code: `edk2/MdeModulePkg/Library/BootDiscoveryPolicyUiLib/BootDiscoveryPolicyUiLib.c`
* FormSet: `Boot Discovery Policy`, GUID `5b6f7107-bb3c-4660-92cd-542690280bbd`,
  class GUID = `EFI_IFR_BOOT_MAINTENANCE_GUID`

```text
Boot Discovery Policy  [FormSet]
`-- [Form 0x0001] "Boot Discovery Policy"
    `-- [oneof] Boot Discovery Policy (var BootDiscoveryPolicy,
                   flags NUMERIC_SIZE_4 | INTERACTIVE | RESET_REQUIRED)
          options: Minimal (0, default; PcdBootDiscoveryPolicy = 0),
                   Connect Network Devices (1),
                   Connect All Devices (2)
```

---

### E. CIX System Manager FormSet (all OPI6Plus CIX menus)

* Top-level VFR: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/SetupManagerVfr.Vfr`
* Top-level strings: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/SetupManagerStrings.uni`
* Code: `SetupManager.c` (callbacks, dynamic labels/private FormSets),
  `PmConfigFlash.c` (PMCF SPI apply/reset, live fan duty),
  `PmConfigVar.h`, `PmConfigFlash.h`, `SetupManagerFormId.h`
* FormSet: `CIX System Manager`, GUID `9781127c-c158-42c9-8263-033d98101ec6`,
  class GUID = `gEfiIfrFrontPageGuid`
* VarStores:
  * `PlatformSetupVar` (`PLATFORM_SETUP_DATA`, GUID `5e5b2abf-...`)
  * `SystemTableVar` (`SYSTEM_TABLE`, GUID `31d1bbc6-...`)
  * `PmConfigVar` (`PM_CONFIG_SETUP_DATA`, GUID `8f4c2a10-...`)
  * `NetworkStackVar` (`NETWORK_STACK`, GUID `NETWORK_STACK_SETUP_VARIABLE_GUID`)

#### E.1 Main Form

```text
CIX System Manager  [FormSet, classguid=gEfiIfrFrontPageGuid]
`-- [Form 0x1007] "CIX System Manager"
    |-- subtitle "BIOS Information"
    |-- [text] BIOS Version        (value filled at runtime by SetupManager.c)
    |-- [text] Build Date          (value filled at runtime)
    |-- [date] System Date (name Date, flags STORAGE_TIME, default 2004/1/1)
    |     inconsistentif popup "Try Again" when:
    |       Day == 31 AND Month in {2,4,6,9,11}
    |       Day == 30 AND Month == 2
    |       Day == 29 AND Month == 2 AND Year not in {2004,2008,2012,2016,2020,2024,2028,2032,2036}
    |-- [time] System Time (flags STORAGE_TIME)
    |-- [oneof] System Table Selection (var SystemTableVar.SystemTableSelect,
    |           default PcdSystemTableSelect = 0x00 ACPI)
    |     options: ACPI (0, RESET_REQUIRED), Device Tree (1, RESET_REQUIRED)
    |-- [submenu] Hardware Information -> Form 0x04
    |-- [SUPPRESSIF SystemTableSelect == 0x01 (Device Tree) -> HIDDEN when DT selected]
    |   `-- [submenu] Soc Configuration -> Form 0x02
    |-- [ENDIF]
    |-- [submenu] Platform Configuration -> Form 0x05
    |-- [label] LABEL_PRIVATE_FORM_LIST (dynamically filled by CreateSetupManagerForm at driver init)
    |   `-- [submenu] "SE Configuration" -> external private FormSet (Sec E.13)
    |       (all HII FormSets whose classguid = gCixPrivateSetupFormsetGuid; in OPI6Plus: SeConfigUpdateDxe)
    |-- [label] LABEL_PRIVATE_FORM_END
    `-- subtitle blank / subtitle blank / "Press ESC to exit."
```

#### E.2 Hardware Information Form

```text
`-- [Form 0x0004] "Hardware Information"
    |-- subtitle "Hardware Information"
    |-- [text] "Total Memory"        (dynamic value, SetupManager.c/SocInfo protocol)
    |-- [text] "PCB SKU"             (dynamic value)
    |-- [text] "Board Revision"      (dynamic value)
    |-- [text] "Memory Chip"         (dynamic value)
    |-- [text] "Memory Frequency"    (dynamic value)
    |-- [text] "PMIC Version"        (dynamic value)
    |-- [text] "PD Version"          (dynamic value)
    |-- subtitle "Firmware Information"
    |-- [text] "SE Version"          (dynamic value, FwVersion protocol)
    |-- [text] "PBL Version"         (dynamic value)
    |-- [text] "ATF Version"         (dynamic value)
    |-- [text] "PM Version"          (dynamic value)
    |-- [text] "TEE Version"         (dynamic value)
    |-- [text] "UEFI Version"        (dynamic value)
    |-- [text] "STMM Version"        (dynamic value)
    `-- [text] "EC Version"          (dynamic value)
```

#### E.3 Soc Configuration Form

```text
`-- [Form 0x0002] "Soc Configuration"
    |-- [submenu] CPU Configuration    -> Form 0x14
    |-- [submenu] Memory Configuration -> Form 0x10
    |-- [submenu] PCIE Configuration   -> Form 0x11
    |-- [submenu] USB Configuration    -> Form 0x12
    |-- [submenu] I2C Configuration    -> Form 0x13
    |-- [submenu] GMAC Configuration   -> Form 0x15
    `-- [oneof] SMMU Enable (var PlatformSetupVar.SmmuEnable,
                default PcdAcpiSmmuEnable = TRUE)
          options: Disabled (0, RESET_REQUIRED), Enabled (1, RESET_REQUIRED)
```

#### E.4 CPU Configuration Form

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/CpuMenu/CpuConfig.hfr`
* Strings: `.../CpuMenu/CpuConfig.uni`

```text
`-- [Form 0x0014] "CPU Configuration"
    |-- [oneof] LPI Max State (var PlatformSetupVar.CpuLpiState,
    |           default PcdAcpiCpuLpiState = 3 -> LPI2)
    |     options: Disabled (0), LPI0 (1), LPI1 (2), LPI2 (3); all RESET_REQUIRED
    |-- [oneof] CPPC Interface Type (var PlatformSetupVar.CpuCppcType,
    |           default PcdAcpiCppcType = 1 -> Fast Channel)
    |     options: Disabled (0), Fast Channel (1), Pcc (2); all RESET_REQUIRED
    |-- [GRAYOUTIF TRUE -> ALWAYS GRAYED OUT / LOCKED]
    |   `-- [oneof] CPU Boot Core (var PlatformSetupVar.CpuCoreEnable[0], default 1)
    |         options: Disabled (0, RESET_REQUIRED), Enabled (1, RESET_REQUIRED)
    |-- [ENDIF]
    |-- [SUPPRESSIF FALSE -> ALWAYS VISIBLE]
    |   `-- [oneof] SPE Enable (var PlatformSetupVar.SPEEnable,
    |               default FixedPcdGetBool(PcdSPEEn); PcdSPEEn dec default = 0xFF)
    |         options: Disabled (0, RESET_REQUIRED), Enabled (1, RESET_REQUIRED)
    |-- [ENDIF]
    |-- [SUPPRESSIF CpuCoreNum < 2 -> VISIBLE ONLY WHEN core count >= 2]
    |   `-- [oneof] CPU Core 1 (var CpuCoreEnable[1], default PcdCpuCore1En = TRUE)
    |         options: Disabled (0), Enabled (1); reset required
    |-- [ENDIF]
    |-- ... repeated for CPU Core N = 2..11:
    |     [SUPPRESSIF CpuCoreNum < (N+1)] [oneof] "CPU Core N"
    |       var PlatformSetupVar.CpuCoreEnable[N], default PcdCpuCoreNEn = TRUE
    |       options: Disabled (0, RESET_REQUIRED), Enabled (1, RESET_REQUIRED)
    |     [ENDIF]
    `-- (CPU Core 11: SUPPRESSIF CpuCoreNum < 12; CpuCoreNum is populated at
         runtime by PlatformSetupVariableInitDxe/GetValidCpuCoreNum)
```

#### E.5 Memory Configuration Form

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/MemMenu/MemoryConfig.hfr`
* Strings: `.../MemMenu/MemoryConfig.uni`

```text
`-- [Form 0x0010] "Memory Configuration"
    |-- [oneof] Memory Data Rate (var MemFreq, default PcdMemFreq = 0xFFFF Auto)
    |     options: 1600MT/s (800), 2133MT/s (1067), 2750MT/s (1375),
    |              3200MT/s (1600), 3733MT/s (1867), 4266MT/s (2133),
    |              4800MT/s (2400), 5500MT/s (2750), 6000MT/s (3000),
    |              6400MT/s (3200), Auto (0xFFFF); all RESET_REQUIRED
    |-- [oneof] Memory Harvesting (var MemHarvesting, default PcdMemHarvesting = 0xFF Auto)
    |     options: "Channel 2 + Channel 3" (0xC), "Channel 0 + 1 + 2 + 3" (0xF),
    |              Auto (0xFF); all RESET_REQUIRED
    |-- [oneof] WR LinkECC (var MemWrLEcc, default 0xFF Auto)
    |     options: Disabled (0x0), Enabled (0x1), Auto (0xFF); RESET_REQUIRED
    |-- [oneof] RD LinkECC (var MemRdLEcc, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] Inline ECC (var MemIEcc, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] WrDBI (var MemWrDbi, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] RdDBI (var MemRdDbi, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] WckAlwaysOn (var WckAlwaysOn, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] DataMask (var DataMask, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] RFM (var RfmEn, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] AutoPrechage (var AutoPrechargeEn, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] PBR (var PbrEn, default 0xFF Auto)
    |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [oneof] MBIST (var MbistEn, default PcdMemMbistEn = 0xFF Auto)
    |     options: Disabled (0x0), DDRC BIST (0x1), DDRPI BIST (0x2), Auto (0xFF)
    |-- [oneof] MBIST Mode (var MbistMode, default 0xFF Auto)
    |     option Auto (0xFF, always available)
    |     [SUPPRESSIF NOT MbistEn == 0x1 -> options below VISIBLE ONLY when MBIST=DDRC BIST]
    |       options: MOVI1_3N (0), LIMIT_MOVI (1)
    |     [ENDIF]
    |     [SUPPRESSIF NOT MbistEn == 0x2 -> options below VISIBLE ONLY when MBIST=DDRPI BIST]
    |       options: MOVI1_3N (0), MARCH_C (1), GALPAT (2), PRBS (3)
    |     [ENDIF]
    |-- [oneof] Port Priority (var PortPriority, default PcdMemPortPriority = 0xFF Auto)
    |     options: Fixed (0x0), QOS Based (0x1), Auto (0xFF)
    |-- [SUPPRESSIF NOT PortPriority == 0x1 -> HIDDEN unless PortPriority = QOS Based]
    |   |-- [oneof] BDW P0 (var BdwP0Override, default 0x0 Auto)
    |   |     options: Auto (0), Manual (1)
    |   |-- [SUPPRESSIF BdwP0Override == 0x0 -> numeric HIDDEN in Auto; visible only Manual]
    |   |   `-- [numeric] "    Value" (var BdwP0, min 0, max 100, default PcdMemBdwP0=30)
    |   |-- [ENDIF]
    |   |-- [oneof] BDW Overflow P0 (var MemBdwOvflowP0, default 0xFF Auto)
    |   |     options: Disabled (0), Enabled (1), Auto (0xFF)
    |   |-- [oneof] BDW P1 (var BdwP1Override, default 0x0 Auto)
    |   |     options: Auto (0), Manual (1)
    |   |-- [SUPPRESSIF BdwP1Override == 0x0 -> numeric HIDDEN in Auto; visible only Manual]
    |   |   `-- [numeric] "    Value" (var BdwP1, min 0, max 100, default PcdMemBdwP1=70)
    |   |-- [ENDIF]
    |   `-- [oneof] BDW Overflow P1 (var MemBdwOvflowP1, default 0xFF Auto)
    |         options: Disabled (0), Enabled (1), Auto (0xFF)
    |-- [ENDIF]
    |-- [SUPPRESSIF NOT PortPriority == 0x0 -> HIDDEN unless PortPriority = Fixed]
    |   |-- [oneof] R_Priority P0 (var MemRPriorityP0Override, default 0x0 Auto)
    |   |     options: Auto (0), Manual (1)
    |   |-- [SUPPRESSIF MemRPriorityP0Override == 0x0 -> numeric HIDDEN in Auto]
    |   |   `-- [numeric] "    Value" (var MemRPriorityP0, min 0, max 7, default 4)
    |   |-- [ENDIF]
    |   |-- [oneof] W_Priority P0 (var MemWPriorityP0Override, default 0x0 Auto)
    |   |     options: Auto (0), Manual (1)
    |   |-- [SUPPRESSIF MemWPriorityP0Override == 0x0 -> numeric HIDDEN in Auto]
    |   |   `-- [numeric] "    Value" (var MemWPriorityP0, min 0, max 7, default 4)
    |   |-- [ENDIF]
    |   |-- [oneof] R_Priority P1 (var MemRPriorityP1Override, default 0x0 Auto)
    |   |     options: Auto (0), Manual (1)
    |   |-- [SUPPRESSIF MemRPriorityP1Override == 0x0 -> numeric HIDDEN in Auto]
    |   |   `-- [numeric] "    Value" (var MemRPriorityP1, min 0, max 7, default 4)
    |   |-- [ENDIF]
    |   |-- [oneof] W_Priority P1 (var MemWPriorityP1Override, default 0x0 Auto)
    |   |     options: Auto (0), Manual (1)
    |   |-- [SUPPRESSIF MemWPriorityP1Override == 0x0 -> numeric HIDDEN in Auto]
    |   |   `-- [numeric] "    Value" (var MemWPriorityP1, min 0, max 7, default 4)
    |   `-- [ENDIF]
    |-- [ENDIF]
    |-- [oneof] Break Point (var MemBreakPoint, default PcdMemBreakPoint = 0xFF Auto)
    |     options: Disabled (0x00), Enabled (0x01), Auto (0xFF); RESET_REQUIRED
    `-- [oneof] Eye Scan (var MemEyeScan, default PcdMemEyeScan = 0xFF Auto)
          options: Disabled (0x00), Enabled (0x01), Auto (0xFF); RESET_REQUIRED
```

#### E.6 PCIe Configuration Form

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/PcieMenu/PcieConfig.hfr`
* Strings: `.../PcieMenu/PcieConfig.uni`
* OPI6Plus defines `PCIE_RP0_X4_SLOT`, so Port0 uses the "X4" strings and
  omits the X8 bandwidth option.

```text
`-- [Form 0x0011] "PCIE Configuration"
    |-- [oneof] PCIe 64-bit Window (var PlatformSetupVar.PcieBarWindow,
    |           option Auto flagged DEFAULT -> default Auto)
    |     options: Auto (0), 16G (stock) (1), 32G (2), 64G (3),
    |              128G (experimental) (4); all RESET_REQUIRED
    |-- [submenu] "PCI Express X4(Port0)"   -> Form 0x100 (PCIE_RP0_X4_SLOT)
    |-- [submenu] "PCI Express X4(Port1)"   -> Form 0x101
    |-- [submenu] "PCI Express X2(Port2)"   -> Form 0x102
    |-- [submenu] "PCI Express X1_1(Port4)" -> Form 0x103 (string label "Port4", index 3)
    `-- [submenu] "PCI Express X1_0(Port3)" -> Form 0x104 (string label "Port3", index 4)

`-- [Form 0x0100] "PCI Express X4(Port0)" (index 0)
    |-- [oneof] "PCI Express X4(Port0)" (var PcieRpEnable[0], default TRUE)
    |     options: Disabled (0), Enabled (1); RESET_REQUIRED
    |-- [SUPPRESSIF PcieRpEnable[0] == 0x0 -> all items below HIDDEN when port disabled]
    |   |-- [oneof] PCIe Bandwidth (var PcieWidth[0], default PcdPcieRootPort0LaneNum=0x02 -> X4)
    |   |     options: X1 (0), X2 (1), X4 (2), [X8 (3) omitted by PCIE_RP0_X4_SLOT]
    |   |-- [oneof] PCIe Max Speed (var PcieMaxSpeed[0], default Pcd...MaxSpeed=0x03 -> Gen4)
    |   |     options: Gen1 (0), Gen2 (1), Gen3 (2), Gen4 (3)
    |   |-- [SUPPRESSIF FALSE -> ALWAYS VISIBLE]
    |   |   `-- [oneof] Target Link Speed (var PcieTargetLinkSpeed[0],
    |   |               default Pcd...SpeedGen=0x04 -> 16.0 GT/s)
    |   |         options: 2.5 GT/s (1), 5.0 GT/s (2), 8.0 GT/s (3), 16.0 GT/s (4)
    |   |-- [ENDIF]
    |   |-- [oneof] ASPM Max Support (var PcieAspmMaxSupport[0],
    |   |           default Pcd...MaxAspmSupport=0x02 -> L1)
    |   |     options: Disable (0), L0s (1), L1 (2), L0sL1 (3)
    |   |-- [oneof] ASPM (var PcieAspm[0], default Pcd...AspmSupport=0x00 -> Disable)
    |   |     option Disable (0) always available
    |   |     [SUPPRESSIF NOT (PcieAspmMaxSupport[0] in {1,3}) -> L0s VISIBLE ONLY when max L0s or L0sL1]
    |   |       option L0s (1)
    |   |     [ENDIF]
    |   |     [SUPPRESSIF NOT (PcieAspmMaxSupport[0] in {2,3}) -> L1 VISIBLE ONLY when max L1 or L0sL1]
    |   |       option L1 (2)
    |   |     [ENDIF]
    |   |     [SUPPRESSIF NOT (PcieAspmMaxSupport[0] == 3) -> L0sL1 VISIBLE ONLY when max L0sL1]
    |   |       option L0sL1 (3)
    |   |     [ENDIF]
    |   |-- [oneof] PCIe L1 Substates (L1.1 / L1.2) (var PcieL1Substates[0],
    |   |           option Disabled flagged DEFAULT -> default Disabled)
    |   |     options: Disabled (0), L1.1 Only (1), L1.2 Only (2), L1.1 and L1.2 (3)
    |   |-- [oneof] Max Payload Support (var PcieMaxPayload[0],
    |   |           default Pcd...MaxPayload=0x02 -> 512 Bytes)
    |   |     options: 128 Bytes (0), 256 Bytes (1), 512 Bytes (2)
    |   |-- [SUPPRESSIF FALSE -> ALWAYS VISIBLE]
    |   |   |-- [oneof] Maximum Read Request (var PcieMaxReadRequest[0],
    |   |   |           default Pcd...MaxReadRequest=0x03 -> 1024 Bytes)
    |   |   |     options: 128 (0), 256 (1), 512 (2), 1024 (3), 2048 (4), 4096 (5) Bytes
    |   |   `-- [oneof] DTI Support (var PcieDtiEnable[0], default Pcd...DtiEnable=0x00 -> Disabled)
    |   |         options: Disabled (0), Enabled (1)
    |   |-- [ENDIF]
    |   |-- [numeric] LinkUp Timeout(ms) (var PcieLinkTimeout[0], questionid 0x3000,
    |   |            flags DISPLAY_UINT_DEC | NUMERIC_SIZE_2 | INTERACTIVE | RESET_REQUIRED,
    |   |            min 300, max 1000, step 10, default Pcd...LinkUpTimeout=300)
    |-- [ENDIF]
    `-- endform

`-- [Form 0x0101] "PCI Express X4(Port1)" (index 1)
    |-- [oneof] "PCI Express X4(Port1)" (var PcieRpEnable[1], default TRUE)
    |     options: Disabled (0), Enabled (1); RESET_REQUIRED
    |-- [SUPPRESSIF PcieRpEnable[1] == 0x0 -> HIDDEN when port disabled]
    |   |-- [oneof] PCIe Bandwidth (var PcieWidth[1], default Pcd...LaneNum=0x02 -> X4)
    |   |     options: X1 (0), X2 (1), X4 (2)
    |   |-- [oneof] PCIe Max Speed (default 0x03 Gen4): Gen1(0), Gen2(1), Gen3(2), Gen4(3)
    |   |-- [SUPPRESSIF FALSE] [oneof] Target Link Speed (default 0x04 -> 16.0 GT/s):
    |   |    2.5 GT/s(1), 5.0 GT/s(2), 8.0 GT/s(3), 16.0 GT/s(4) [ENDIF]
    |   |-- [oneof] ASPM Max Support (default 0x02 L1):
    |   |    Disable(0), L0s(1), L1(2), L0sL1(3)
    |   |-- [oneof] ASPM (default 0x00 Disable):
    |   |    Disable(0) always; L0s(1) only if MaxSupport in {1,3};
    |   |    L1(2) only if MaxSupport in {2,3}; L0sL1(3) only if MaxSupport == 3
    |   |-- [oneof] PCIe L1 Substates (default Disabled): Disabled(0), L1.1(1), L1.2(2), Both(3)
    |   |-- [oneof] Max Payload Support (default 0x02 -> 512 Bytes):
    |   |    128(0), 256(1), 512(2)
    |   |-- [SUPPRESSIF FALSE]
    |   |   |-- [oneof] Maximum Read Request (default 0x03 -> 1024 Bytes): 128..4096 (0..5)
    |   |   `-- [oneof] DTI Support (default disabled): Disabled(0), Enabled(1)
    |   |-- [ENDIF]
    |   |-- [numeric] LinkUp Timeout(ms) (questionid 0x3001, 300..1000 step 10, default 300)
    |-- [ENDIF]
    `-- endform

`-- [Form 0x0102] "PCI Express X2(Port2)" (index 2)
    |-- [oneof] "PCI Express X2(Port2)" (var PcieRpEnable[2], default TRUE)
    |     options: Disabled (0), Enabled (1); RESET_REQUIRED
    |-- [SUPPRESSIF PcieRpEnable[2] == 0x0 -> HIDDEN when port disabled]
    |   |-- [oneof] PCIe Bandwidth (var PcieWidth[2], default Pcd...LaneNum=0x00 -> X1)
    |   |     options: X1 (0), X2 (1)
    |   |-- [oneof] PCIe Max Speed (default 0x03 Gen4): Gen1..Gen4 (0..3)
    |   |-- [SUPPRESSIF FALSE] [oneof] Target Link Speed (default 0x04 -> 16.0 GT/s):
    |   |    2.5/5.0/8.0/16.0 GT/s (1..4) [ENDIF]
    |   |-- [oneof] ASPM Max Support (default 0x02 L1): Disable(0), L0s(1), L1(2), L0sL1(3)
    |   |-- [oneof] ASPM (default Disable): same option visibility rules as Port0/1
    |   |-- [oneof] PCIe L1 Substates (default Disabled): Disabled(0), L1.1(1), L1.2(2), Both(3)
    |   |-- [oneof] Max Payload Support (default 0x02 -> 512 Bytes): 128(0), 256(1), 512(2)
    |   |-- [SUPPRESSIF FALSE]
    |   |   |-- [oneof] Maximum Read Request (default 0x03): 128..4096 (0..5)
    |   |   `-- [oneof] DTI Support (default disabled): Disabled(0), Enabled(1)
    |   |-- [ENDIF]
    |   |-- [numeric] LinkUp Timeout(ms) (questionid 0x3002, 300..1000 step 10, default 300)
    |-- [ENDIF]
    `-- endform

`-- [Form 0x0103] "PCI Express X1_1(Port4)" (index 3; label says Port4)
    |-- [oneof] "PCI Express X1_1(Port4)" (var PcieRpEnable[3], default TRUE)
    |     options: Disabled (0), Enabled (1); RESET_REQUIRED
    |-- [SUPPRESSIF PcieRpEnable[3] == 0x0 -> HIDDEN when port disabled]
    |   |-- [oneof] PCIe Bandwidth (var PcieWidth[3], default Pcd...LaneNum=0x00 -> X1)
    |   |     option: X1 (0) only
    |   |-- [oneof] PCIe Max Speed (default 0x03 Gen4): Gen1..Gen4 (0..3)
    |   |-- [SUPPRESSIF FALSE] [oneof] Target Link Speed (default 0x04 -> 16.0 GT/s):
    |   |    2.5/5.0/8.0/16.0 GT/s (1..4) [ENDIF]
    |   |-- [oneof] ASPM Max Support (default 0x02 L1): Disable(0), L0s(1), L1(2), L0sL1(3)
    |   |-- [oneof] ASPM (default Disable): same option visibility rules as Port0/1
    |   |-- [oneof] PCIe L1 Substates (default Disabled): Disabled(0), L1.1(1), L1.2(2), Both(3)
    |   |-- [oneof] Max Payload Support (default 0x02 -> 512 Bytes): 128(0), 256(1), 512(2)
    |   |-- [SUPPRESSIF FALSE]
    |   |   |-- [oneof] Maximum Read Request (default 0x03): 128..4096 (0..5)
    |   |   `-- [oneof] DTI Support (default disabled): Disabled(0), Enabled(1)
    |   |-- [ENDIF]
    |   |-- [numeric] LinkUp Timeout(ms) (questionid 0x3003, 300..1000 step 10, default 300)
    |-- [ENDIF]
    `-- endform

`-- [Form 0x0104] "PCI Express X1_0(Port3)" (index 4; label says Port3)
    |-- [oneof] "PCI Express X1_0(Port3)" (var PcieRpEnable[4], default TRUE)
    |     options: Disabled (0), Enabled (1); RESET_REQUIRED
    |-- [SUPPRESSIF PcieRpEnable[4] == 0x0 -> HIDDEN when port disabled]
    |   |-- [oneof] PCIe Bandwidth (var PcieWidth[4], default Pcd...LaneNum=0x00 -> X1)
    |   |     option: X1 (0) only
    |   |-- [oneof] PCIe Max Speed (default 0x03 Gen4): Gen1..Gen4 (0..3)
    |   |-- [SUPPRESSIF FALSE] [oneof] Target Link Speed (default 0x04 -> 16.0 GT/s):
    |   |    2.5/5.0/8.0/16.0 GT/s (1..4) [ENDIF]
    |   |-- [oneof] ASPM Max Support (default 0x02 L1): Disable(0), L0s(1), L1(2), L0sL1(3)
    |   |-- [oneof] ASPM (default Disable): same option visibility rules as Port0/1
    |   |-- [oneof] PCIe L1 Substates (default Disabled): Disabled(0), L1.1(1), L1.2(2), Both(3)
    |   |-- [oneof] Max Payload Support (default 0x02 -> 512 Bytes): 128(0), 256(1), 512(2)
    |   |-- [SUPPRESSIF FALSE]
    |   |   |-- [oneof] Maximum Read Request (default 0x03): 128..4096 (0..5)
    |   |   `-- [oneof] DTI Support (default disabled): Disabled(0), Enabled(1)
    |   |-- [ENDIF]
    |   |-- [numeric] LinkUp Timeout(ms) (questionid 0x3004, 300..1000 step 10, default 300)
    |-- [ENDIF]
    `-- endform
```

#### E.7 USB Configuration Form

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/UsbMenu/UsbConfig.hfr`
* Strings: `.../UsbMenu/UsbConfig.uni`

```text
`-- [Form 0x0012] "USB Configuration"
    |-- [oneof] USB2 Controller 0 (var Usb2Control0Enable, default Pcd = TRUE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] USB2 Controller 1 (var Usb2Control1Enable, default TRUE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] USB2 Controller 2 (var Usb2Control2Enable, default TRUE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] USB2 Controller 3 (var Usb2Control3Enable, default TRUE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] USB3 Controller 0 (var Usb3Control0Enable, default TRUE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] USB3 Controller 1 (var Usb3Control1Enable, default TRUE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] USB3 DRD Controller 0 Role (var Usb3Control0DataRole, default FALSE -> Host)
    |     options: Host (0), Device (1); RESET_REQUIRED
    |-- [oneof] USBC DRD Controller Role (var UsbCDrdControl0DataRole, default FALSE -> Host)
    |     options: Host (0), Device (1); RESET_REQUIRED
    |-- [oneof] USB-C DRD Controller 0 (var UsbCDrdControl0Enable)
    |     options: Disabled (0, RESET_REQUIRED), Enabled (1, DEFAULT | RESET_REQUIRED)
    |-- [oneof] USB-C Controller 0 (var UsbCControl0Enable)
    |     options: Disabled (0, RESET_REQUIRED), Enabled (1, DEFAULT | RESET_REQUIRED)
    |-- [oneof] USB-C Controller 1 (var UsbCControl1Enable)
    |     options: Disabled (0, RESET_REQUIRED), Enabled (1, DEFAULT | RESET_REQUIRED)
    `-- [oneof] USB-C Controller 2 (var UsbCControl2Enable)
          options: Disabled (0, RESET_REQUIRED), Enabled (1, DEFAULT | RESET_REQUIRED)
```

#### E.8 I2C Configuration Form

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/I2cMenu/I2cConfig.hfr`
* Strings: `.../I2cMenu/I2cConfig.uni`
* UI labels are 1-based ("I2C Controller 1..8") while varid/PCD index is
  0-based (`PcdI2c0..7`). OPI6Plus `PcdI2cCtrlEn = 0xF7` (bit 3 = 0).

```text
`-- [Form 0x0013] "I2C Configuration"
    |-- [submenu] I2C Controller 1 -> Form 0x300 (index 0, PcdI2c0)
    |-- [submenu] I2C Controller 2 -> Form 0x301 (index 1, PcdI2c1)
    |-- [submenu] I2C Controller 3 -> Form 0x302 (index 2, PcdI2c2)
    |-- [submenu] I2C Controller 4 -> Form 0x303 (index 3, PcdI2c3)
    |-- [submenu] I2C Controller 5 -> Form 0x304 (index 4, PcdI2c4)
    |-- [submenu] I2C Controller 6 -> Form 0x305 (index 5, PcdI2c5)
    |-- [submenu] I2C Controller 7 -> Form 0x306 (index 6, PcdI2c6)
    `-- [submenu] I2C Controller 8 -> Form 0x307 (index 7, PcdI2c7)

`-- [Form 0x0300] "I2C Controller 1"  (index 0)
    |-- [SUPPRESSIF ((PcdI2cCtrlEn >> 0) & 1) == 0 -> enable HIDDEN if control bit 0 clear]
    |   `-- [oneof] I2C Controller 1 (var I2cEnable[0], default PcdI2c0En = TRUE)
    |         options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [ENDIF]
    |-- [SUPPRESSIF I2cEnable[0] == 0x0 -> bus freq HIDDEN when controller disabled]
    |   `-- [oneof] I2C Bus Frequency (var I2cBusFreq[0], default PcdI2c0BusFreq=400000)
    |         options: 50KHz(50000), 100KHz(100000), 400KHz(400000), 1MHz(1000000)
    |-- [ENDIF]
`-- [Form 0x0301] "I2C Controller 2"  (index 1)
    |-- [SUPPRESSIF ((PcdI2cCtrlEn >> 1) & 1) == 0 -> enable HIDDEN if bit 1 clear]
    |   `-- [oneof] I2C Controller 2 (var I2cEnable[1], default TRUE): Disabled(0), Enabled(1)
    |-- [ENDIF]
    |-- [SUPPRESSIF I2cEnable[1] == 0x0 -> bus freq HIDDEN when disabled]
    |   `-- [oneof] I2C Bus Frequency (var I2cBusFreq[1], default PcdI2c1BusFreq=100000)
    |         options: 50KHz, 100KHz, 400KHz, 1MHz
    |-- [ENDIF]
`-- [Form 0x0302] "I2C Controller 3"  (index 2)
    |-- [SUPPRESSIF ((PcdI2cCtrlEn >> 2) & 1) == 0 -> enable HIDDEN if bit 2 clear]
    |   `-- [oneof] I2C Controller 3 (var I2cEnable[2], default TRUE): Disabled(0), Enabled(1)
    |-- [ENDIF]
    |-- [SUPPRESSIF I2cEnable[2] == 0x0 -> bus freq HIDDEN when disabled]
    |   `-- [oneof] I2C Bus Frequency (var I2cBusFreq[2], default PcdI2c2BusFreq=100000)
    |         options: 50KHz, 100KHz, 400KHz, 1MHz
    |-- [ENDIF]
`-- [Form 0x0303] "I2C Controller 4"  (index 3, PcdI2c3)
    |-- [SUPPRESSIF ((PcdI2cCtrlEn >> 3) & 1) == 0 -> enable HIDDEN; OPI6Plus bit3=0 (0xF7)]
    |   `-- [oneof] I2C Controller 4 (var I2cEnable[3], default PcdI2c3En = TRUE)
    |         options: Disabled(0), Enabled(1); RESET_REQUIRED   <-- HIDDEN in OPI6Plus
    |-- [ENDIF]
    |-- [SUPPRESSIF I2cEnable[3] == 0x0 -> bus freq HIDDEN when disabled]
    |   `-- [oneof] I2C Bus Frequency (var I2cBusFreq[3], default PcdI2c3BusFreq=400000)
    |         options: 50KHz, 100KHz, 400KHz, 1MHz
    |         (default I2cEnable[3]=TRUE so bus frequency is shown on a fresh variable store)
    |-- [ENDIF]
`-- [Form 0x0304] "I2C Controller 5"  (index 4)
    |-- [SUPPRESSIF ((PcdI2cCtrlEn >> 4) & 1) == 0 -> enable HIDDEN if bit 4 clear]
    |   `-- [oneof] I2C Controller 5 (var I2cEnable[4], default TRUE): Disabled(0), Enabled(1)
    |-- [ENDIF]
    |-- [SUPPRESSIF I2cEnable[4] == 0x0 -> bus freq HIDDEN when disabled]
    |   `-- [oneof] I2C Bus Frequency (var I2cBusFreq[4], default PcdI2c4BusFreq=100000)
    |         options: 50KHz, 100KHz, 400KHz, 1MHz
    |-- [ENDIF]
`-- [Form 0x0305] "I2C Controller 6"  (index 5)
    |-- [SUPPRESSIF ((PcdI2cCtrlEn >> 5) & 1) == 0 -> enable HIDDEN if bit 5 clear]
    |   `-- [oneof] I2C Controller 6 (var I2cEnable[5], default TRUE): Disabled(0), Enabled(1)
    |-- [ENDIF]
    |-- [SUPPRESSIF I2cEnable[5] == 0x0 -> bus freq HIDDEN when disabled]
    |   `-- [oneof] I2C Bus Frequency (var I2cBusFreq[5], default PcdI2c5BusFreq=100000)
    |         options: 50KHz, 100KHz, 400KHz, 1MHz
    |-- [ENDIF]
`-- [Form 0x0306] "I2C Controller 7"  (index 6)
    |-- [SUPPRESSIF ((PcdI2cCtrlEn >> 6) & 1) == 0 -> enable HIDDEN if bit 6 clear]
    |   `-- [oneof] I2C Controller 7 (var I2cEnable[6], default TRUE): Disabled(0), Enabled(1)
    |-- [ENDIF]
    |-- [SUPPRESSIF I2cEnable[6] == 0x0 -> bus freq HIDDEN when disabled]
    |   `-- [oneof] I2C Bus Frequency (var I2cBusFreq[6], default PcdI2c6BusFreq=50000)
    |         options: 50KHz, 100KHz, 400KHz, 1MHz
    |-- [ENDIF]
`-- [Form 0x0307] "I2C Controller 8"  (index 7)
    |-- [SUPPRESSIF ((PcdI2cCtrlEn >> 7) & 1) == 0 -> enable HIDDEN if bit 7 clear]
    |   `-- [oneof] I2C Controller 8 (var I2cEnable[7], default TRUE): Disabled(0), Enabled(1)
    |-- [ENDIF]
    |-- [SUPPRESSIF I2cEnable[7] == 0x0 -> bus freq HIDDEN when disabled]
    |   `-- [oneof] I2C Bus Frequency (var I2cBusFreq[7], default PcdI2c7BusFreq=100000)
            options: 50KHz, 100KHz, 400KHz, 1MHz
    |-- [ENDIF]
```

#### E.9 GMAC Configuration Form

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/GmacMenu/GmacConfig.hfr`
* Strings: `.../GmacMenu/GmacConfig.uni`

```text
`-- [Form 0x0015] "GMAC Configuration"
    |-- [oneof] GMAC0 (var PlatformSetupVar.GmacEnable[0], default PcdGmac0Enable = FALSE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [numeric] GMAC0 MacAddress (var GmacMacAddr[0],
    |            flags DISPLAY_UINT_HEX | NUMERIC_SIZE_8, min 0, max 0xFFFFFFFFFFFF,
    |            default from FixedPcdGetBool(PcdGmac0MacAddress); PCD value 0x3A0E03040506)
    |-- [oneof] GMAC1 (var GmacEnable[1], default PcdGmac1Enable = FALSE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    `-- [numeric] GMAC1 MacAddress (var GmacMacAddr[1], hex size 8, min 0,
                max 0xFFFFFFFFFFFF, default PCD 0x3A0E03040507)
```

#### E.10 Platform Configuration Form (incl. Fan controls)

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/PlatformMenu/Platform.hfr`
* Strings: `.../PlatformMenu/Platform.uni` (also contains Overclock strings)
* Code callbacks: `SetupManager.c` (`SetupManagerCallback`),
  `PmConfigFlash.c` (`PmConfigApplyLiveFanDuty`, `PmConfigApplyToSpi`,
  `PmConfigResetStockSpi`)

```text
`-- [Form 0x0005] "Platform Configuration"
    |-- [oneof] Network Stack (var NetworkStackVar.Enable,
    |           default PcdNetworkStackSupport = FALSE -> Disabled)
    |     options: Disabled (0, RESET_REQUIRED), Enabled (1, RESET_REQUIRED)
    |-- [SUPPRESSIF NetworkStackVar.Enable == 0x0 -> items below HIDDEN when Network Stack disabled]
    |   |-- [oneof] Ipv4 Pxe Boot (var Ipv4Pxe, default PcdIPv4PXESupport = TRUE)
    |   |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |   |-- [oneof] Ipv6 Pxe Boot (var Ipv6Pxe, default PcdIPv6PXESupport = TRUE)
    |   |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |   |-- [oneof] Ipv4 Http Boot (var Ipv4Http, default PcdIPv4HttpSupport = TRUE)
    |   |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |   `-- [oneof] Ipv6 Http Boot (var Ipv6Http, default PcdIPv6HttpSupport = TRUE)
    |         options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [ENDIF]
    |-- [oneof] Restore AC Power Loss (var StateAfterG3, questionid 0x1800,
    |           flags NUMERIC_SIZE_1 | INTERACTIVE | RESET_REQUIRED,
    |           default PcdStateAfterG3 = 0x00)
    |     options: Power Off (0 = S5, RESET_REQUIRED), Power On (1 = S0, RESET_REQUIRED)
    |     (string "Last State" exists in Platform.uni but is not an option)
    |-- [SUPPRESSIF FALSE -> ALWAYS VISIBLE]
    |   `-- [oneof] DTB Menu Entry (var DtbMenuEntry, option Table 0 has DEFAULT)
    |         options: Table 0 (0, default), Table 1 (1), Table 2 (2), Table 3 (3);
    |                  all RESET_REQUIRED
    |-- [ENDIF]
    |-- [oneof] SOC Watchdog Timer (var SocWatchdogTimer,
    |           default PcdSocWatchdogTimer = 0x01 -> Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] RTC Wakeup (var RtcWakeup, default PcdRtcWakeup = 0x00 -> Disabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] Light Sensor Control (var LightSensorCtrl,
    |           default PcdLightSensorCtrl = 0x01 -> AP Mode)
    |     options: EC Mode (0, RESET_REQUIRED), AP Mode (1, RESET_REQUIRED)
    |-- [oneof] Support SPCR (var SpcrEnable, default PcdAcpiSpcrEnable = FALSE)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] EC Fan Mode (var EcFanMode, default PcdEcDefaultFanMode = 0)
    |     options: Auto Mode (0, RESET_REQUIRED), Performance Mode (1, RESET_REQUIRED)
    |-- [numeric] Manual Fan Duty (%, 0 = Auto) (var PmConfigVar.ManualFanDuty,
    |            questionid QUESTION_MANUAL_FAN_DUTY = 0x1852,
    |            flags DISPLAY_UINT_DEC | NUMERIC_SIZE_1 | INTERACTIVE | RESET_REQUIRED,
    |            min 0, max 100, step 1, default 0)
    |     callback on CHANGING calls PmConfigApplyLiveFanDuty(Value->u8):
    |       0 = automatic 5-zone thermal curve; 1..100 = fixed PWM duty (%),
    |       applied live to EC and locked from UEFI boot through Linux.
    |-- [oneof] Debug Mode (var DebugMode, default 0 -> Disabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [SUPPRESSIF FALSE -> ALWAYS VISIBLE]
    |   `-- [oneof] Fastboot hotkey (F) (var FastBootHotKeyEnable, default 0)
    |         options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [ENDIF]
    |-- [SUPPRESSIF FALSE -> ALWAYS VISIBLE]
    |   `-- [oneof] Force to recovery (var ForceToRecovery, default 0)
    |         options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [ENDIF]
    |-- [SUPPRESSIF SystemTableSelect == 0x01 (Device Tree) -> HIDDEN when DT selected]
    |   `-- [submenu] Device Power Control -> Form 0x311
    |       (visible in OPI6Plus default ACPI mode, since PcdSystemTableSelect=0)
    |-- [ENDIF]
    |-- [SUPPRESSIF FALSE -> ALWAYS VISIBLE]
    |   |-- [submenu] Overclock & Power Tuning (PMCF SPI) -> Form 0x314
    |   |-- [submenu] Voltage Rail Overrides (mV)        -> Form 0x313
    |   `-- [submenu] Clock Gating Control               -> Form 0x312
    `-- [ENDIF]

`-- [Form 0x0311] "Device Power Control"
    |-- [oneof] GFX Device Power (var GfxPower, default PcdGfxPower=1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] Touch Panel Power (var TouchPanelPower, default 1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] TPM Power (var TpmPower, default 1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] WWAN Power (var WwanPower, default 1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] Pcie X2 Slot Power (var PcieX2SlotPower, default 1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] Finger Print Power (var FingerPrintPower, default 1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] WLAN Power (var WlanPower, default 1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] M.2 SSD Power (var M2SsdPower, default 1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] On-Board Lan Power (var OnBoardLanPower, default 1 Enabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] ISP camera0 (var IspCamera0Power, default Pcd = 0x00 Disabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] ISP camera1 (var IspCamera1Power, default Pcd = 0x00 Disabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] ISP camera2 (var IspCamera2Power, default Pcd = 0x00 Disabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    `-- [oneof] ISP camera3 (var IspCamera3Power, default Pcd = 0x00 Disabled)
          options: Disabled(0), Enabled(1); RESET_REQUIRED

`-- [Form 0x0312] "Clock Gating Control"
    |-- [oneof] CPU Core Clock Gating (var CpuCoreClkGating, default 0 Disabled)
    |     options: Disabled(0), Enabled(1); RESET_REQUIRED
    |-- [oneof] DSU Clock Gating (var DsuClkGating, default 0 Disabled)
    |-- [oneof] GICD Clock Gating (var GicdClkGating, default 0 Disabled)
    |-- [oneof] CI700 Clock Gating (var Ci700ClkGating, default 0 Disabled)
    |-- [oneof] SYS-NI700 Clock Gating (var SysNi700ClkGating, default 0 Disabled)
    |-- [oneof] MM-NI700 Clock Gating (var MmNi700ClkGating, default 0 Disabled)
    |-- [oneof] PCIE-NI700 Clock Gating (var PcieNi700ClkGating, default 0 Disabled)
    |-- [oneof] SMN-NI700 Clock Gating (var SmnNi700ClkGating, default 0 Disabled)
    |-- [oneof] GPU Clock Gating (var GpuClkGating, default 0 Disabled)
    |-- [oneof] DPU0 Clock Gating (var Dpu0ClkGating, default 0 Disabled)
    |-- [oneof] DPU1 Clock Gating (var Dpu1ClkGating, default 0 Disabled)
    |-- [oneof] DPU2 Clock Gating (var Dpu2ClkGating, default 0 Disabled)
    |-- [oneof] DPU3 Clock Gating (var Dpu3ClkGating, default 0 Disabled)
    |-- [oneof] DPU4 Clock Gating (var Dpu4ClkGating, default 0 Disabled)
    `-- [oneof] VPU Clock Gating (var VpuClkGating, default 0 Disabled)
          (all options above: Disabled(0), Enabled(1); RESET_REQUIRED)
```

#### E.11 Voltage Rail Overrides (mV) Form

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/VoltageMenu/VoltageConfig.hfr`
* Strings: `.../VoltageMenu/VoltageConfig.uni`
  (same tokens are also duplicated in `PlatformMenu/Platform.uni`)
* All items: `flags = DISPLAY_UINT_DEC | NUMERIC_SIZE_2 | RESET_REQUIRED`,
  step 5 mV, help = target rail voltage in mV.

```text
`-- [Form 0x0313] "Voltage Rail Overrides (mV)"
    |-- subtitle "SoC / GPU / CPU Voltage Rails (millivolts)"
    |-- [numeric] VDD_SOC Voltage (mV)         (var VddSocVoltage,        min 600, max 1000, default 750)
    |-- [numeric] VDD_GPU Voltage (mV)         (var VddGpuVoltage,        min 600, max 1050, default 800)
    |-- [numeric] VDD_DPU Voltage (mV)         (var VddDpuVoltage,        min 600, max 1000, default 750)
    |-- [numeric] VDD_CPU Big Core 0 (mV)      (var VddCpuBigCore0Voltage, min 600, max 1100, default 800)
    |-- [numeric] VDD_CPU Big Core 1 (mV)      (var VddCpuBigCore1Voltage, min 600, max 1100, default 800)
    |-- [numeric] VDD_CPU Mid Core 0 (mV)      (var VddCpuMidCore0Voltage, min 600, max 1100, default 800)
    |-- [numeric] VDD_CPU Mid Core 1 (mV)      (var VddCpuMidCore1Voltage, min 600, max 1100, default 800)
    `-- [numeric] VDD_CPU Little Cores (mV)    (var VddCpuLitCoreVoltage,  min 600, max 1050, default 800)
```

#### E.12 Overclock & Power Tuning (PMCF SPI) Form

* Source: `edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/OverclockMenu/OverclockConfig.hfr`
* Labels: strings are in `.../PlatformMenu/Platform.uni` (there is no
  `OverclockMenu/*.uni`; `OverclockConfig.hfr` is included by `SetupManagerVfr.Vfr`)
* Code callbacks: `SetupManager.c` handles
  `QUESTION_PMCF_APPLY_SPI (0x1850)`, `QUESTION_PMCF_RESET_SPI (0x1851)`,
  and `QUESTION_MANUAL_FAN_DUTY (0x1852)`; SPI patching in `PmConfigFlash.c`.

```text
`-- [Form 0x0314] "Overclock & Power Tuning (PMCF SPI)"
    |-- subtitle "DVFS / Clock & Voltage Margin"
    |-- [oneof] 100 MHz Fine Frequency Steps (var PmConfigVar.Opp100MMode)
    |     options: Auto (Orange Pi Stock) (0, DEFAULT),
    |              Disabled (1), Enabled (2)
    |-- [oneof] Vmin Voltage Margin Lock (var PmConfigVar.VminDisableMode)
    |     options: Auto (Orange Pi Stock) (0, DEFAULT),
    |              Active (Safe Guardband) (1), Disabled (Unlock Margin) (2)
    |-- [oneof] Vmin Silicon Profile (var PmConfigVar.VminProfileMode)
    |     options: Auto (Orange Pi Stock) (0, DEFAULT),
    |              Profile 0 (1), Profile 1 (2), Profile 2 (3), Profile 3 (4)
    |-- [oneof] NoC Interconnect Idle Throttling (var PmConfigVar.NocIdleMode)
    |     options: Auto (Orange Pi Stock) (0, DEFAULT),
    |              Disabled (Max Performance) (1), Level 1 (2), Level 2 (Stock) (3)
    |-- subtitle "Sustained Power & Thermal Limits (SPT / TDP)"
    |-- [oneof] SPT Power/Thermal Cap Policy (var PmConfigVar.SptMaskMode)
    |     options: Auto (Orange Pi Stock) (0, DEFAULT),
    |              Disabled (Uncapped) (1), Custom Fast + Slow TDP (2),
    |              Custom All (Fast+Slow+Die) (3)
    |-- [numeric] Fast Boost Power Limit (mW) (var SptFastPowerMw,
    |            flags DISPLAY_UINT_DEC | NUMERIC_SIZE_2,
    |            min 15000, max 65000, step 1000, default 45000)
    |-- [numeric] Sustained Power Limit (mW) (var SptSlowPowerMw,
    |            flags DISPLAY_UINT_DEC | NUMERIC_SIZE_2,
    |            min 15000, max 55000, step 1000, default 35000)
    |-- [numeric] SPT Die Temperature Target (C) (var SptDieTempC,
    |            flags DISPLAY_UINT_DEC | NUMERIC_SIZE_2,
    |            min 70, max 105, step 1, default 95)
    |-- subtitle "Thermal Protection & PM Watchdog"
    |-- [oneof] SoC Thermal Trip Override (var PmConfigVar.ThermalTripMode)
    |     options: Auto (Orange Pi Stock) (0, DEFAULT), Custom (1)
    |-- [numeric] SoC Thermal Trip Temperature (C) (var ThermalTripC,
    |            flags DISPLAY_UINT_DEC | NUMERIC_SIZE_2,
    |            min 75, max 115, step 1, default 105)
    |-- [numeric] PM Watchdog Timeout (0 = Stock 5s) (var WdtTimeoutSec,
    |            flags DISPLAY_UINT_DEC | NUMERIC_SIZE_2,
    |            min 0, max 120, step 5, default 0)
    |-- subtitle "SPI NOR Flash Actions (0x3FC000)"
    |-- [action] ">>> APPLY PMCF TO SPI FLASH (0x3FC000) <<<"
    |            (flags INTERACTIVE, key QUESTION_PMCF_APPLY_SPI = 0x1850;
    |             callback patching csu_pm_config.bin with CRC + readback verify)
    `-- [action] ">>> RESET PMCF TO FACTORY ORANGE PI STOCK <<<"
                 (flags INTERACTIVE, key QUESTION_PMCF_RESET_SPI = 0x1851;
                  callback restores factory csu_pm_config.bin)
```

Note: `Platform.uni` also contains legacy per-cluster OPP strings
(`STR_OC_SEC_OPP`, `STR_OC_OPP_*`, `STR_OC_VOLT_OFF_*`, etc.) that are not
referenced by the current `OverclockConfig.hfr`.

#### E.13 SE Configuration private FormSet (dynamic, inserted into CIX System Manager)

* Source VFR: `edk2-platforms/Platform/CIX/Sky1/Drivers/SeConfigUpdateDxe/SeConfigUpdateHii.vfr`
* Strings: `edk2-platforms/Platform/CIX/Sky1/Drivers/SeConfigUpdateDxe/SeConfigUpdateHii.uni`
* Code: `edk2-platforms/Platform/CIX/Sky1/Drivers/SeConfigUpdateDxe/SeConfigUpdateDxe.c`
* FormSet: `SE Configuration`, GUID `45f0def4-de9a-449e-8502-4948c4f430e0`,
  class GUID = `gCixPrivateSetupFormsetGuid` (`3182bd97-...`)
* `SetupManagerDxeEntryPoint` calls `CreateSetupManagerForm()` and inserts
  goto entries for every FormSet with class GUID `gCixPrivateSetupFormsetGuid`
  at `LABEL_PRIVATE_FORM_LIST` inside the CIX System Manager main form.

```text
SE Configuration  [FormSet, classguid=gCixPrivateSetupFormsetGuid]
`-- [Form 0x0500] "SE Configuration"
    `-- [oneof] Memory Tagging Extension (var SeConfigSetupVar.MemTagExtension)
          options: Disabled (0, DEFAULT), Enabled (1)
```
