; Uninstaller icon: the same B icon as the installer and the app (Tauri's config has no uninstaller icon field).
!define MUI_UNICON "${TAURIDIR}\icons\icon.ico"

; Display name (0.3.9). `productName` stays "Ki-board Aquarium Companion" on purpose: Tauri builds the install directory, the
; uninstall registry key and the settings key from it, so renaming it would install next to an old version instead of over it.
; Only what the user sees is renamed here: the Apps list entry and the Start Menu / desktop shortcut.
; This file is UTF-8 with BOM so makensis reads the Chinese text.
!define OTH_NAME "摸鱼 Off the Hook Companion"

!macro NSIS_HOOK_POSTINSTALL
  WriteRegStr SHCTX "${UNINSTKEY}" "DisplayName" "${OTH_NAME}"
  IfFileExists "$SMPROGRAMS\${PRODUCTNAME}.lnk" 0 +3
    Delete "$SMPROGRAMS\${OTH_NAME}.lnk"
    Rename "$SMPROGRAMS\${PRODUCTNAME}.lnk" "$SMPROGRAMS\${OTH_NAME}.lnk"
  IfFileExists "$DESKTOP\${PRODUCTNAME}.lnk" 0 +3
    Delete "$DESKTOP\${OTH_NAME}.lnk"
    Rename "$DESKTOP\${PRODUCTNAME}.lnk" "$DESKTOP\${OTH_NAME}.lnk"
!macroend

!macro NSIS_HOOK_PREUNINSTALL
  Delete "$SMPROGRAMS\${OTH_NAME}.lnk"
  Delete "$DESKTOP\${OTH_NAME}.lnk"
!macroend
