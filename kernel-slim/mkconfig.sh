#!/bin/bash
# Slim kernel config for the Lumia 925 (MSM8960), derived from the working multi_v7-based config.
# Run in WSL: bash mkconfig.sh   -> /root/build-slim/.config
set -e
K=/root/slim-src            # clean copy of /root/build/linux-7.3 (O= builds need a clean tree)
O=/root/build-slim
mkdir -p $O
cp /root/build/linux-7.3/.config $O/.config
C="$K/scripts/config --file $O/.config"

# --- identity / compression ---
$C --set-str LOCALVERSION "-lumia925"
$C --disable KERNEL_GZIP --enable KERNEL_LZ4

# --- other ARM platforms: every ARCH_*/SOC_* defined in arch/arm/mach-*/Kconfig except Qualcomm ---
for s in $(grep -hoE '^(menu)?config (ARCH|SOC|MACH)_[A-Z0-9_]+' $K/arch/arm/mach-*/Kconfig | awk '{print $2}' | sort -u); do
    case $s in ARCH_QCOM|ARCH_QCOM_RESERVE_SMEM|ARCH_MSM8960|ARCH_MSM8X60|ARCH_MSM8974|ARCH_MDM9615) continue;; esac
    $C --disable $s
done
$C --disable ARCH_MSM8X60 --disable ARCH_MSM8974 --disable ARCH_MDM9615
$C --disable ARCH_VIRT --disable ARCH_MULTI_V6

# --- buses / storage the phone does not have ---
$C --disable PCI --disable SCSI --disable ATA --disable MD --disable MTD --disable NVME_CORE
$C --disable MMC_SDHCI --disable MMC_DW --disable MMC_SPI
$C --disable PARPORT --disable PCCARD --disable RAPIDIO --disable FIREWIRE --disable THUNDERBOLT

# --- networking hardware: keep cfg80211/mac80211 + WCN36XX only ---
$C --disable ETHERNET --disable USB_NET_DRIVERS --disable NET_DSA --disable CAN --disable BT
$C --disable NFC --disable IEEE802154 --disable ATM --disable WAN --disable HAMRADIO --disable NET_9P
$C --disable PHYLIB --disable SFP --disable MDIO_DEVICE
for v in $(grep -oE '^CONFIG_WLAN_VENDOR_[A-Z0-9_]+=y' $O/.config | sed 's/CONFIG_//;s/=y//'); do
    [ $v = WLAN_VENDOR_ATH ] || $C --disable $v
done
$C --disable ATH9K --disable ATH9K_HTC --disable ATH10K --disable ATH11K --disable ATH12K --disable CARL9170 --disable ATH6KL --disable AR5523 --disable ATH5K
$C --enable WCN36XX

# --- graphics / media: Xorg runs on efifb (fbdev) ---
$C --disable DRM --disable MEDIA_SUPPORT --disable BACKLIGHT_CLASS_DEVICE --disable FB_SIMPLE
$C --enable FB --enable FB_EFI --enable FRAMEBUFFER_CONSOLE

# --- USB: gadget via ChipIdea only; no host-side class drivers ---
$C --disable USB_STORAGE --disable USB_UAS --disable USB_SERIAL --disable USB_DWC2 --disable USB_DWC3
$C --disable USB_MUSB_HDRC --disable USB_ISP1760 --disable USB_OHCI_HCD --disable USB_XHCI_HCD
$C --disable USB_PRINTER --disable USB_ACM --disable USB_HSO --disable USB_IPHETH --disable USB_CDNS_SUPPORT
$C --disable USB_HID --disable TYPEC --disable USB_ONBOARD_DEV

# --- input: gpio-keys, PMIC power key, RMI4 (module), uinput, evdev (module) ---
$C --disable INPUT_JOYSTICK --disable INPUT_TABLET --disable INPUT_MOUSE --disable INPUT_TOUCHSCREEN
$C --disable KEYBOARD_ATKBD --disable SERIO --disable GAMEPORT
$C --disable HID_RMI --disable RMI4_F03 --disable RMI4_F03_SERIO   # F03 (PS/2 passthrough, needs serio) is selected by HID_RMI; this chip has no F03

# --- misc subsystems not present ---
$C --disable STAGING --disable WATCHDOG --disable VIRTIO_MENU --disable VIRTIO --disable VHOST_MENU
$C --disable XEN --disable HYPERV --disable CHROME_PLATFORMS --disable SURFACE_PLATFORMS --disable GREYBUS
$C --disable COMEDI --disable SOUNDWIRE --disable FPGA --disable FSI --disable MOST --disable PECI --disable HTE
$C --disable CDX_BUS --disable MAILBOX_TEST --disable PCI_ENDPOINT --disable NTB --disable MEMSTICK --disable ACCESSIBILITY
$C --disable SPI --disable W1 --disable SPMI --disable I3C --disable HSI --disable PPS --disable PTP_1588_CLOCK
$C --disable PWM --disable IPMI_HANDLER --disable TCG_TPM --disable RC_CORE --disable LIBNVDIMM --disable INTERCONNECT
# SPM power collapse (cpuidle) with the Windows SAW values, SPC off by default (power/SLEEP-RE.md)
$C --enable CPU_IDLE --enable QCOM_SPM --enable ARM_QCOM_SPM_CPUIDLE

# --- filesystems: keep ext4, vfat, ntfs3, exfat, fuse, overlay, squashfs, tmpfs, pstore ---
for f in BTRFS_FS XFS_FS JFS_FS GFS2_FS OCFS2_FS NILFS2_FS F2FS_FS NFS_FS NFSD CIFS SMB_SERVER CEPH_FS \
         AFS_FS CODA_FS UBIFS_FS JFFS2_FS UDF_FS HFS_FS HFSPLUS_FS ROMFS_FS CRAMFS EROFS_FS MINIX_FS \
         QNX4FS_FS QNX6FS_FS SYSV_FS UFS_FS BEFS_FS BFS_FS EFS_FS VXFS_FS OMFS_FS HPFS_FS ADFS_FS AFFS_FS \
         ORANGEFS_FS ECRYPT_FS ZONEFS_FS BCACHEFS_FS ISO9660_FS AUTOFS_FS QUOTA NETFS_SUPPORT; do
    $C --disable $f
done

# --- debugging overhead (zImage size/runtime); keep kallsyms + pstore for oops logs ---
$C --disable FUNCTION_TRACER --disable FUNCTION_GRAPH_TRACER --disable DYNAMIC_FTRACE --disable FTRACE
$C --disable KPROBES --disable PROFILING --disable DEBUG_INFO_BTF --disable SLUB_DEBUG

# --- boot-critical input/LED drivers built in (no modprobe at boot; touch is ready before X starts) ---
$C --enable INPUT_EVDEV --enable RMI4_CORE --enable RMI4_I2C --enable LEDS_PM8058 --enable INPUT_PMIC8XXX_PWRKEY

make -C $K O=$O ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- olddefconfig >/dev/null
echo "=y: $(grep -c '=y' $O/.config)  =m: $(grep -c '=m' $O/.config)"
