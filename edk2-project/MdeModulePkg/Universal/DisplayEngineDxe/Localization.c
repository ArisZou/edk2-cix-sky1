/** @file
  Common UI chrome localization driven by the UEFI PlatformLang variable.

  Supports en-US, fr-FR, de-DE, es-ES, it-IT and pt-PT.  All accented
  characters used here are in the Latin-1 Supplement range (U+00A0..U+00FF)
  covered by FontAtlas.h.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Localization.h"
#include <Guid/GlobalVariable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

typedef enum {
  ChromeLangEn = 0,
  ChromeLangFr,
  ChromeLangDe,
  ChromeLangEs,
  ChromeLangIt,
  ChromeLangPt,
  ChromeLangCount
} CHROME_LANG;

STATIC CONST GUI_CHROME_STRINGS  mChromeTable[ChromeLangCount] = {
  // en-US
  {
    L"HELP / INFO",
    L"Back (Bksp)",
    L"Discard (Esc)",
    L"Save (F10)",
    L"Apply",
    L"Cancel",
    L"OK",
    L"Yes",
    L"No",
    L"Up/Down: Navigate   Enter/Click: Open/Edit   Bksp/Right-Click: Back   Esc: Discard & Exit   F10: Save & Exit",
    L"Enter/Click: Apply   Bksp/Esc: Cancel",
    L"* Unsaved",
    L"No configurable items on this page. Press Backspace or Right-Click to go back.",
    L"CONFIRM",
    L"NOTICE",
    L"CONFIRMATION",
    L"Select Option",
    L"Edit Number",
    L"Change Boot Order",
    L"Entry",
    L"Up (+)",
    L"Down (-)",
    L"Save Configuration",
    L"Save configuration changes?",
    L"Save",
    L"Discard Changes",
    L"Discard unsaved changes?",
    L"Discard",
    L"Keep Editing",
    L"Reset System",
    L"Reset the system now?",
    L"Reset",
    L"Cancel",
    L"UNSAVED CHANGES",
    L"Configuration has changed. Save changes before leaving this menu?",
    L"Save",
    L"Discard",
    L"Cancel"
  },
  // fr-FR
  {
    L"AIDE / INFOS",
    L"Retour (Bksp)",
    L"Abandonner (Esc)",
    L"Enregistrer (F10)",
    L"Appliquer",
    L"Annuler",
    L"OK",
    L"Oui",
    L"Non",
    L"Haut/Bas : Naviguer   Entrée/Clic : Ouvrir/Modifier   Bksp/Clic droit : Retour   Esc : Abandonner et quitter   F10 : Enregistrer et quitter",
    L"Entrée/Clic : Appliquer   Bksp/Échap : Annuler",
    L"* Non enregistré",
    L"Aucun élément configurable sur cette page. Appuyez sur Retour arrière ou Clic droit pour revenir.",
    L"CONFIRMER",
    L"AVIS",
    L"CONFIRMATION",
    L"Choisir une option",
    L"Modifier la valeur",
    L"Modifier l'ordre de démarrage",
    L"Entrée",
    L"Monter (+)",
    L"Descendre (-)",
    L"Enregistrer la configuration",
    L"Enregistrer les modifications de configuration ?",
    L"Enregistrer",
    L"Abandonner les modifications",
    L"Abandonner les modifications non enregistrées ?",
    L"Abandonner",
    L"Continuer",
    L"Réinitialiser le système",
    L"Réinitialiser le système maintenant ?",
    L"Réinitialiser",
    L"Annuler",
    L"MODIFICATIONS NON ENREGISTRÉES",
    L"La configuration a changé. Enregistrer les modifications avant de quitter ce menu ?",
    L"Enregistrer",
    L"Abandonner",
    L"Annuler"
  },
  // de-DE
  {
    L"HILFE / INFO",
    L"Zurück (Bksp)",
    L"Verwerfen (Esc)",
    L"Speichern (F10)",
    L"Anwenden",
    L"Abbrechen",
    L"OK",
    L"Ja",
    L"Nein",
    L"Hoch/Runter: Navigieren   Eingabe/Klick: Öffnen/Bearbeiten   Bksp/Rechtsklick: Zurück   Esc: Verwerfen & Beenden   F10: Speichern & Beenden",
    L"Eingabe/Klick: Anwenden   Bksp/Esc: Abbrechen",
    L"* Ungespeichert",
    L"Keine konfigurierbaren Elemente auf dieser Seite. Rücktaste oder Rechtsklick zum Zurückgehen.",
    L"BESTÄTIGEN",
    L"HINWEIS",
    L"BESTÄTIGUNG",
    L"Option auswählen",
    L"Zahl bearbeiten",
    L"Startreihenfolge ändern",
    L"Eintrag",
    L"Hoch (+)",
    L"Runter (-)",
    L"Konfiguration speichern",
    L"Konfigurationsänderungen speichern?",
    L"Speichern",
    L"Änderungen verwerfen",
    L"Ungespeicherte Änderungen verwerfen?",
    L"Verwerfen",
    L"Weiter bearbeiten",
    L"System zurücksetzen",
    L"System jetzt zurücksetzen?",
    L"Zurücksetzen",
    L"Abbrechen",
    L"UNGESPEICHERTE ÄNDERUNGEN",
    L"Die Konfiguration wurde geändert. Änderungen vor dem Verlassen speichern?",
    L"Speichern",
    L"Verwerfen",
    L"Abbrechen"
  },
  // es-ES
  {
    L"AYUDA / INFO",
    L"Atrás (Bksp)",
    L"Descartar (Esc)",
    L"Guardar (F10)",
    L"Aplicar",
    L"Cancelar",
    L"OK",
    L"Sí",
    L"No",
    L"Arriba/Abajo: Navegar   Intro/Clic: Abrir/Editar   Bksp/Clic derecho: Atrás   Esc: Descartar y salir   F10: Guardar y salir",
    L"Intro/Clic: Aplicar   Bksp/Esc: Cancelar",
    L"* Sin guardar",
    L"No hay elementos configurables en esta página. Pulse Retroceso o Clic derecho para volver.",
    L"CONFIRMAR",
    L"AVISO",
    L"CONFIRMACIÓN",
    L"Seleccionar opción",
    L"Editar número",
    L"Cambiar orden de arranque",
    L"Entrada",
    L"Subir (+)",
    L"Bajar (-)",
    L"Guardar configuración",
    L"¿Guardar los cambios de configuración?",
    L"Guardar",
    L"Descartar cambios",
    L"¿Descartar los cambios sin guardar?",
    L"Descartar",
    L"Seguir editando",
    L"Reiniciar sistema",
    L"¿Reiniciar el sistema ahora?",
    L"Reiniciar",
    L"Cancelar",
    L"CAMBIOS SIN GUARDAR",
    L"La configuración ha cambiado. ¿Guardar los cambios antes de salir de este menú?",
    L"Guardar",
    L"Descartar",
    L"Cancelar"
  },
  // it-IT
  {
    L"AIUTO / INFO",
    L"Indietro (Bksp)",
    L"Annulla (Esc)",
    L"Salva (F10)",
    L"Applica",
    L"Annulla",
    L"OK",
    L"Sì",
    L"No",
    L"Su/Giù: Naviga   Invio/Clic: Apri/Modifica   Bksp/Clic destro: Indietro   Esc: Annulla ed esci   F10: Salva ed esci",
    L"Invio/Clic: Applica   Bksp/Esc: Annulla",
    L"* Non salvato",
    L"Nessun elemento configurabile in questa pagina. Premi Backspace o Clic destro per tornare.",
    L"CONFERMA",
    L"AVVISO",
    L"CONFERMA",
    L"Seleziona opzione",
    L"Modifica numero",
    L"Cambia ordine di avvio",
    L"Voce",
    L"Su (+)",
    L"Giù (-)",
    L"Salva configurazione",
    L"Salvare le modifiche alla configurazione?",
    L"Salva",
    L"Annulla modifiche",
    L"Annullare le modifiche non salvate?",
    L"Annulla",
    L"Continua modifica",
    L"Riavvia sistema",
    L"Riavviare il sistema ora?",
    L"Riavvia",
    L"Annulla",
    L"MODIFICHE NON SALVATE",
    L"La configurazione è cambiata. Salvare le modifiche prima di uscire?",
    L"Salva",
    L"Annulla",
    L"Annulla"
  },
  // pt-PT
  {
    L"AJUDA / INFO",
    L"Voltar (Bksp)",
    L"Descartar (Esc)",
    L"Guardar (F10)",
    L"Aplicar",
    L"Cancelar",
    L"OK",
    L"Sim",
    L"Não",
    L"Cima/Baixo: Navegar   Enter/Clique: Abrir/Editar   Bksp/Clique direito: Voltar   Esc: Descartar e sair   F10: Guardar e sair",
    L"Enter/Clique: Aplicar   Bksp/Esc: Cancelar",
    L"* Não guardado",
    L"Não há itens configuráveis nesta página. Prima Retrocesso ou Clique direito para voltar.",
    L"CONFIRMAR",
    L"AVISO",
    L"CONFIRMAÇÃO",
    L"Selecionar opção",
    L"Editar número",
    L"Alterar ordem de arranque",
    L"Entrada",
    L"Subir (+)",
    L"Descer (-)",
    L"Guardar configuração",
    L"Guardar as alterações de configuração?",
    L"Guardar",
    L"Descartar alterações",
    L"Descartar as alterações não guardadas?",
    L"Descartar",
    L"Continuar a editar",
    L"Reiniciar sistema",
    L"Reiniciar o sistema agora?",
    L"Reiniciar",
    L"Cancelar",
    L"ALTERAÇÕES NÃO GUARDADAS",
    L"A configuração foi alterada. Guardar as alterações antes de sair deste menu?",
    L"Guardar",
    L"Descartar",
    L"Cancelar"
  }
};

STATIC CHROME_LANG  mCurrentLang = ChromeLangEn;

STATIC
CHROME_LANG
DetectPlatformLang (
  VOID
  )
{
  CHAR8       Lang[32];
  UINTN       Size;
  EFI_STATUS  Status;
  UINTN       Len;

  ZeroMem (Lang, sizeof (Lang));
  Size   = sizeof (Lang) - 1;
  Status = gRT->GetVariable (
                  EFI_PLATFORM_LANG_VARIABLE_NAME,
                  &gEfiGlobalVariableGuid,
                  NULL,
                  &Size,
                  Lang
                  );
  if (EFI_ERROR (Status)) {
    return ChromeLangEn;
  }

  Len = (Size < sizeof (Lang)) ? Size : (sizeof (Lang) - 1);
  Lang[Len] = '\0';

  if ((Len >= 2) && (Lang[0] == 'f') && (Lang[1] == 'r')) {
    return ChromeLangFr;
  }
  if ((Len >= 2) && (Lang[0] == 'd') && (Lang[1] == 'e')) {
    return ChromeLangDe;
  }
  if ((Len >= 2) && (Lang[0] == 'e') && (Lang[1] == 's')) {
    return ChromeLangEs;
  }
  if ((Len >= 2) && (Lang[0] == 'i') && (Lang[1] == 't')) {
    return ChromeLangIt;
  }
  if ((Len >= 2) && (Lang[0] == 'p') && (Lang[1] == 't')) {
    return ChromeLangPt;
  }

  return ChromeLangEn;
}

CONST GUI_CHROME_STRINGS *
GuiChromeRefresh (
  VOID
  )
{
  mCurrentLang = DetectPlatformLang ();
  return &mChromeTable[mCurrentLang];
}
