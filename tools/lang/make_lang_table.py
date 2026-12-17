"""Writes src/am_lang_table.h: the F1 menu's, Config.exe's and the Esc box's text in the game's other languages.

    python tools/lang/make_lang_table.py

Each row is the English text (as the code has it) and its Spanish, French, German, Italian and Japanese; the header
holds them as UTF-8 in escaped C strings, so the sources stay ASCII. A missing translation (None) shows the English.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# en: (es, fr, de, it, ja)
ROWS = [
    # pages, buttons, prompts
    ("video", ("vídeo", "vidéo", "Video", "video", "映像")),
    ("controls", ("controles", "commandes", "Steuerung", "comandi", "操作")),
    ("ok", ("aceptar", "ok", "OK", "ok", "決定")),
    ("back", ("atrás", "retour", "zurück", "indietro", "戻る")),
    ("play", ("jugar", "jouer", "spielen", "gioca", "プレイ")),
    ("close", ("cerrar", "fermer", "schließen", "chiudi", "閉じる")),
    ("back to game", ("volver al juego", "retour au jeu", "zurück zum Spiel", "torna al gioco",
                      "ゲームに戻る")),
    ("quit game", ("salir del juego", "quitter le jeu", "Spiel beenden", "esci dal gioco",
                   "ゲームを終了")),
    ("restore defaults", ("restaurar teclas", "touches par défaut", "Standardtasten", "tasti predefiniti",
                          "初期設定に戻す")),
    ("DRIVING", ("CONDUCCIÓN", "CONDUITE", "FAHREN", "GUIDA", "運転")),
    ("CAR & CAMERA", ("COCHE Y CÁMARA", "VOITURE ET CAMÉRA", "AUTO & KAMERA", "AUTO E CAMERA",
                      "車とカメラ")),
    ("MENUS", ("MENÚS", "MENUS", "MENÜS", "MENU", "メニュー")),
    # settings
    ("render scale", ("escala de render", "échelle de rendu", "Renderskalierung", "scala di rendering",
                      "描画倍率")),
    ("screen shape", ("forma de pantalla", "format d'écran", "Bildformat", "formato schermo",
                      "画面比率")),
    ("race display", ("marcadores", "affichage course", "Rennanzeige", "indicatori gara", "レース表示")),
    ("anti-aliasing", ("antialiasing", "anticrénelage", "Kantenglättung", "antialiasing",
                       "アンチエイリアス")),
    ("texture filtering", ("filtrado de texturas", "filtrage textures", "Texturfilter", "filtro texture",
                           "テクスチャフィルタ")),
    ("hi-res textures", ("texturas HD", "textures HD", "HD-Texturen", "texture HD",
                         "高解像度テクスチャ")),
    ("picture scaling", ("escalado de imagen", "mise à l'échelle", "Bildskalierung", "scalatura immagine",
                         "画像の拡大")),
    ("display", ("pantalla", "affichage", "Anzeige", "schermo", "表示")),
    ("vsync", ("vsync", "vsync", "VSync", "vsync", "垂直同期")),
    ("language", ("idioma", "langue", "Sprache", "lingua", "言語")),
    ("keyboard play", ("jugar con teclado", "jeu au clavier", "Tastatur", "gioco da tastiera",
                       "キーボード操作")),
    ("unlock everything", ("desbloquear todo", "tout débloquer", "alles freischalten", "sblocca tutto",
                           "すべて解放")),
    # values
    ("match display", ("igualar pantalla", "selon l'écran", "wie Bildschirm", "come lo schermo",
                       "画面に合わせる")),
    ("auto  desktop", ("auto  escritorio", "auto  bureau", "auto  Desktop", "auto  desktop",
                       "自動  デスクトップ")),
    ("4:3  original", ("4:3  original", "4:3  d'origine", "4:3  Original", "4:3  originale",
                       "4:3  オリジナル")),
    ("screen edges", ("bordes", "bords de l'écran", "Bildschirmrand", "bordi schermo", "画面の端")),
    ("centered", ("centrado", "centré", "zentriert", "centrato", "中央")),
    ("off", ("no", "non", "aus", "no", "オフ")),
    ("on", ("sí", "oui", "an", "sì", "オン")),
    ("smooth", ("suave", "lisse", "weich", "morbida", "なめらか")),
    ("sharp pixels", ("píxeles nítidos", "pixels nets", "scharfe Pixel", "pixel nitidi",
                      "くっきり")),
    ("window", ("ventana", "fenêtre", "Fenster", "finestra", "ウィンドウ")),
    ("fullscreen", ("pantalla completa", "plein écran", "Vollbild", "schermo intero",
                    "フルスクリーン")),
    # the controls
    ("accelerator", ("acelerador", "accélérateur", "Gas", "acceleratore", "アクセル")),
    ("brake", ("freno", "frein", "Bremse", "freno", "ブレーキ")),
    ("emergency brake", ("freno de mano", "frein à main", "Handbremse", "freno a mano",
                         "サイドブレーキ")),
    ("steer left", ("girar a la izquierda", "tourner à gauche", "links lenken", "sterza a sinistra",
                    "左にハンドル")),
    ("steer right", ("girar a la derecha", "tourner à droite", "rechts lenken", "sterza a destra",
                     "右にハンドル")),
    ("up shift", ("subir marcha", "monter un rapport", "hochschalten", "marcia su", "シフトアップ")),
    ("down shift", ("bajar marcha", "rétrograder", "runterschalten", "marcia giù",
                    "シフトダウン")),
    ("rear view", ("vista trasera", "vue arrière", "Rückspiegel", "vista posteriore", "後方視点")),
    ("change view", ("cambiar vista", "changer de vue", "Ansicht wechseln", "cambia visuale", "視点切替")),
    ("hazard lights", ("emergencia", "feux de détresse", "Warnblinker", "luci d'emergenza",
                       "ハザード")),
    ("horn", ("claxon", "klaxon", "Hupe", "clacson", "クラクション")),
    ("start / pause", ("inicio / pausa", "start / pause", "Start / Pause", "start / pausa",
                       "スタート / ポーズ")),
    ("menu up", ("menú arriba", "menu haut", "Menü hoch", "menu su", "メニュー上")),
    ("menu down", ("menú abajo", "menu bas", "Menü runter", "menu giù", "メニュー下")),
    ("menu left, steer", ("menú ←, girar", "menu ←, tourner", "Menü ←, lenken",
                          "menu ←, sterza", "メニュー←、ハンドル")),
    ("menu right, steer", ("menú →, girar", "menu →, tourner", "Menü →, lenken",
                           "menu →, sterza", "メニュー→、ハンドル")),
    # each setting's help
    ("Match display picks the multiple of the Xbox's 640x480 that suits your screen. Higher is sharper; costs GPU only.",
     ("Igualar pantalla elige el múltiplo de los 640x480 de Xbox que va con tu pantalla. Más alto, más nítido; "
      "solo cuesta GPU.",
      "Selon l'écran choisit le multiple du 640x480 de la Xbox adapté à votre écran. Plus haut, plus net ; "
      "ne coûte que du GPU.",
      "Wie Bildschirm wählt das Vielfache der 640x480 der Xbox, das zu deinem Bildschirm passt. Höher ist "
      "schärfer; kostet nur GPU.",
      "Come lo schermo sceglie il multiplo dei 640x480 di Xbox adatto al tuo schermo. Più alto, più nitido; "
      "pesa solo sulla GPU.",
      "「画面に合わせる」は画面に合うXboxの640x480の倍率を選びます。高いほど鮮明（GPUのみ使用）。")),
    ("Auto matches your desktop. Widescreen shows more track at the sides (Hor+); 4:3 is the original.",
     ("Auto usa la forma de tu escritorio. En panorámico ves más pista a los lados (Hor+); 4:3 es el original.",
      "Auto suit votre bureau. En écran large, plus de piste sur les côtés (Hor+) ; 4:3 est l'original.",
      "Auto folgt dem Desktop. Breitbild zeigt mehr Strecke an den Seiten (Hor+); 4:3 ist das Original.",
      "Auto segue il desktop. In widescreen vedi più pista ai lati (Hor+); 4:3 è l'originale.",
      "自動はデスクトップに合わせます。ワイドでは左右が広く見えます（Hor+）。4:3はオリジナル。")),
    ("Where a wide screen puts position, times, laps and the course map.",
     ("Dónde muestra una pantalla ancha la posición, los tiempos, las vueltas y el mapa.",
      "Où un écran large place la position, les temps, les tours et la carte.",
      "Wo ein Breitbild Position, Zeiten, Runden und die Streckenkarte zeigt.",
      "Dove uno schermo largo mostra posizione, tempi, giri e mappa del circuito.",
      "ワイド画面での順位・タイム・周回・コースマップの位置。")),
    ("SMAA smooths jagged edges on cars, road lines and poles. Ultra catches the most.",
     ("SMAA suaviza los bordes dentados de coches, líneas y postes. Ultra corrige más.",
      "Le SMAA lisse les bords crénelés des voitures, lignes et poteaux. Ultra en corrige le plus.",
      "SMAA glättet Treppenkanten an Autos, Linien und Masten. Ultra glättet am meisten.",
      "SMAA smussa i bordi seghettati di auto, linee e pali. Ultra ne corregge di più.",
      "SMAAで車や白線、ポールのギザギザを滑らかにします。Ultraが最も強力。")),
    ("Anisotropic filtering: a sharper road and walls at a slant.",
     ("Filtrado anisótropo: carretera y muros más nítidos en ángulo.",
      "Filtrage anisotrope : route et murs plus nets en biais.",
      "Anisotrope Filterung: schärfere Straße und Wände im schrägen Blick.",
      "Filtro anisotropico: strada e muri più nitidi in obliquo.",
      "異方性フィルタ：斜めに見える路面や壁が鮮明になります。")),
    ("Uses the texture pack in the textures folder next to the game, if there is one.",
     ("Usa el paquete de texturas de la carpeta textures junto al juego, si lo hay.",
      "Utilise le pack de textures du dossier textures à côté du jeu, s'il existe.",
      "Nutzt das Texturpaket im Ordner textures neben dem Spiel, falls vorhanden.",
      "Usa il pacchetto texture nella cartella textures accanto al gioco, se presente.",
      "ゲームの横のtexturesフォルダにあるテクスチャパックを使います。")),
    ("How the picture is fitted to the screen: smooth, or sharp square pixels.",
     ("Cómo se ajusta la imagen a la pantalla: suave o píxeles cuadrados nítidos.",
      "Comment l'image s'adapte à l'écran : lisse, ou pixels carrés nets.",
      "Wie das Bild an den Bildschirm angepasst wird: weich oder scharfe Pixel.",
      "Come l'immagine si adatta allo schermo: morbida o pixel quadrati nitidi.",
      "画面への合わせ方：なめらか、またはくっきりした四角いピクセル。")),
    ("Borderless fullscreen on the monitor the window is on. Alt+Enter or F11 also switch.",
     ("Pantalla completa sin bordes en el monitor de la ventana. Alt+Intro o F11 también cambian.",
      "Plein écran sans bordure sur l'écran de la fenêtre. Alt+Entrée ou F11 basculent aussi.",
      "Randloses Vollbild auf dem Monitor des Fensters. Alt+Enter oder F11 schalten ebenfalls um.",
      "Schermo intero senza bordi sul monitor della finestra. Anche Alt+Invio o F11.",
      "ウィンドウのあるモニターでボーダーレス全画面。Alt+EnterやF11でも切替。")),
    ("Shows each frame on the monitor's refresh: no tearing. Off shows frames as they are ready.",
     ("Muestra cada fotograma con el refresco del monitor: sin cortes. Con no, en cuanto está listo.",
      "Affiche chaque image au rafraîchissement de l'écran : pas de déchirure. Sinon, dès qu'elle est prête.",
      "Zeigt jedes Bild mit der Bildwiederholung: kein Tearing. Aus zeigt Bilder, sobald sie fertig sind.",
      "Mostra ogni fotogramma al refresh del monitor: niente tearing. No li mostra appena pronti.",
      "モニターの更新に合わせて表示し、ティアリングを防ぎます。オフは完成次第表示。")),
    ("The game's text: messages, help and Xbox Live screens. The menus' picture labels stay English.",
     ("El texto del juego: mensajes, ayuda y pantallas de Xbox Live. Las etiquetas en imagen de los menús siguen en inglés.",
      "Le texte du jeu : messages, aide et écrans Xbox Live. Les libellés en image des menus restent en anglais.",
      "Der Text des Spiels: Meldungen, Hilfe und Xbox-Live-Bildschirme. Bild-Beschriftungen der Menüs bleiben Englisch.",
      "Il testo del gioco: messaggi, aiuto e schermate Xbox Live. Le etichette grafiche dei menu restano in inglese.",
      "ゲームの文章（メッセージ、ヘルプ、Xbox Live画面）。メニューの画像の文字は英語のままです。")),
    ("Drive with the keys below. A controller works alongside it either way.",
     ("Conduce con las teclas de abajo. Un mando funciona a la vez en cualquier caso.",
      "Conduisez avec les touches ci-dessous. Une manette fonctionne aussi dans tous les cas.",
      "Mit den Tasten unten fahren. Ein Controller funktioniert in jedem Fall nebenbei.",
      "Guida con i tasti qui sotto. Un controller funziona comunque insieme.",
      "下のキーで運転します。コントローラーも同時に使えます。")),
    ("Every course and car, the secret ones too, and every tuning level. Your save's own progress is kept.",
     ("Todos los circuitos y coches, también los secretos, y todos los niveles de ajuste. El progreso de tu partida se conserva.",
      "Tous les circuits et voitures, secrets compris, et tous les niveaux de réglage. La progression de votre sauvegarde est conservée.",
      "Alle Strecken und Autos, auch die geheimen, und alle Tuning-Stufen. Der Fortschritt im Spielstand bleibt erhalten.",
      "Tutti i circuiti e le auto, anche quelli segreti, e tutti i livelli di tuning. I progressi del salvataggio restano.",
      "すべてのコースと車（シークレットも）、すべてのチューニングレベル。セーブデータの進行はそのままです。")),
    # the menu's own help and messages
    ("Left and right switch pages. Down picks a setting.",
     ("Izquierda y derecha cambian de página. Abajo elige un ajuste.",
      "Gauche et droite changent de page. Bas choisit un réglage.",
      "Links und rechts wechseln die Seite. Runter wählt eine Einstellung.",
      "Sinistra e destra cambiano pagina. Giù sceglie un'impostazione.",
      "左右でページ切替、下で設定を選びます。")),
    (" (Next start.)", (" (Próximo inicio.)", " (Au prochain lancement.)", " (Beim nächsten Start.)",
                        " (Al prossimo avvio.)", "（次回起動時）")),
    ("Close the menu and carry on. F1 or Esc also closes it.",
     ("Cierra el menú y sigue jugando. F1 o Esc también lo cierran.",
      "Ferme le menu et reprend la partie. F1 ou Échap le ferment aussi.",
      "Schließt das Menü und spielt weiter. F1 oder Esc schließen es auch.",
      "Chiude il menu e riprende. Anche F1 o Esc lo chiudono.",
      "メニューを閉じて続けます。F1やEscでも閉じます。")),
    ("Save and start Auto Modellista.",
     ("Guarda e inicia Auto Modellista.", "Enregistre et lance Auto Modellista.",
      "Speichert und startet Auto Modellista.", "Salva e avvia Auto Modellista.",
      "保存してAuto Modellistaを起動します。")),
    ("Leave Auto Modellista. Asks once more.",
     ("Sale de Auto Modellista. Lo pregunta otra vez.", "Quitte Auto Modellista. Demande confirmation.",
      "Beendet Auto Modellista. Fragt noch einmal nach.", "Esce da Auto Modellista. Chiede conferma.",
      "Auto Modellistaを終了します。確認があります。")),
    ("Close this window. Everything is saved already.",
     ("Cierra esta ventana. Todo está ya guardado.", "Ferme cette fenêtre. Tout est déjà enregistré.",
      "Schließt dieses Fenster. Alles ist schon gespeichert.", "Chiude questa finestra. È già tutto salvato.",
      "このウィンドウを閉じます。設定は保存済みです。")),
    ("Put every key back the way it came.",
     ("Devuelve todas las teclas a su valor inicial.", "Remet toutes les touches par défaut.",
      "Setzt alle Tasten auf den Standard zurück.", "Riporta tutti i tasti come in origine.",
      "すべてのキーを初期設定に戻します。")),
    ("Every key is back to its default.",
     ("Todas las teclas vuelven a su valor inicial.", "Toutes les touches sont revenues par défaut.",
      "Alle Tasten sind zurückgesetzt.", "Tutti i tasti sono tornati predefiniti.",
      "すべてのキーを初期設定に戻しました。")),
    ("Cleared.", ("Borrado.", "Effacé.", "Gelöscht.", "Cancellato.", "解除しました。")),
    ("Saved.", ("Guardado.", "Enregistré.", "Gespeichert.", "Salvato.", "保存しました。")),
    ("Music:", ("Música:", "Musique :", "Musik:", "Musica:", "BGM:")),
    ("Could not save automodellista.ini.",
     ("No se pudo guardar automodellista.ini.", "Impossible d'enregistrer automodellista.ini.",
      "automodellista.ini konnte nicht gespeichert werden.", "Impossibile salvare automodellista.ini.",
      "automodellista.iniを保存できませんでした。")),
    ("Saved. The %s changes the next time you start the game.",
     ("Guardado. %s cambia la próxima vez que inicies el juego.", "Enregistré. %s change au prochain lancement du jeu.",
      "Gespeichert. %s ändert sich beim nächsten Spielstart.", "Salvato. %s cambia al prossimo avvio del gioco.",
      "保存しました。%sは次回の起動から変わります。")),
    ("%s. Enter or a click: press the new key. Right-click or Delete clears it.",
     ("%s. Intro o un clic: pulsa la tecla nueva. Clic derecho o Supr la borra.",
      "%s. Entrée ou un clic : appuyez sur la nouvelle touche. Clic droit ou Suppr l'efface.",
      "%s. Enter oder Klick: neue Taste drücken. Rechtsklick oder Entf löscht sie.",
      "%s. Invio o un clic: premi il nuovo tasto. Clic destro o Canc lo cancella.",
      "%s。Enterかクリックで新しいキーを押します。右クリックかDeleteで解除。")),
    ("Press the key for %s. Esc cancels, Delete clears.",
     ("Pulsa la tecla para %s. Esc cancela, Supr borra.", "Appuyez sur la touche pour %s. Échap annule, Suppr efface.",
      "Taste für %s drücken. Esc bricht ab, Entf löscht.", "Premi il tasto per %s. Esc annulla, Canc cancella.",
      "%sのキーを押してください。Escで取消、Deleteで解除。")),
    ("%s now does %s.", ("%s ahora hace %s.", "%s fait maintenant %s.", "%s macht jetzt %s.", "%s ora fa %s.",
                         "%sは%sになりました。")),
    ("%s now does this. It no longer does %s.",
     ("%s ahora hace esto. Ya no hace %s.", "%s fait maintenant ceci, et plus %s.", "%s macht jetzt dies, nicht mehr %s.",
      "%s ora fa questo. Non fa più %s.", "%sはこれになり、%sではなくなりました。")),
    ("That key stays with the menu (Esc, F1, F11, Delete). Pick another.",
     ("Esa tecla es del menú (Esc, F1, F11, Supr). Elige otra.",
      "Cette touche sert au menu (Échap, F1, F11, Suppr). Choisissez-en une autre.",
      "Diese Taste gehört zum Menü (Esc, F1, F11, Entf). Bitte eine andere wählen.",
      "Quel tasto è del menu (Esc, F1, F11, Canc). Scegline un altro.",
      "そのキーはメニュー用です（Esc、F1、F11、Delete）。別のキーを選んでください。")),
    # the Esc box and the language restart
    ("quit", ("salir", "quitter", "beenden", "esci", "終了")),
    ("no", ("no", "non", "nein", "no", "いいえ")),
    ("yes", ("sí", "oui", "ja", "sì", "はい")),
    ("Quit Auto Modellista?", ("¿Salir de Auto Modellista?", "Quitter Auto Modellista ?", "Auto Modellista beenden?",
                               "Uscire da Auto Modellista?", "Auto Modellistaを終了しますか？")),
    ("Restart now for the new language?",
     ("¿Reiniciar ahora con el nuevo idioma?", "Redémarrer pour la nouvelle langue ?",
      "Jetzt für die neue Sprache neu starten?", "Riavviare ora per la nuova lingua?",
      "新しい言語で今すぐ再起動しますか？")),
    ("No: it changes the next time you start.",
     ("No: cambia la próxima vez que inicies.", "Non : elle change au prochain lancement.",
      "Nein: Sie ändert sich beim nächsten Start.", "No: cambia al prossimo avvio.",
      "いいえ：次回の起動から変わります。")),
]

HEX = set('0123456789abcdefABCDEF')
BS, QUOTE = chr(92), chr(34)


def lit(s):
    if s is None:
        return 'NULL'
    out, prev_hex = '', False
    for c in s.encode('utf-8'):
        ch = chr(c)
        if 0x20 <= c < 0x80 and ch not in (QUOTE, BS):
            if prev_hex and ch in HEX:
                out += QUOTE + ' ' + QUOTE
            out += ch
            prev_hex = False
        else:
            out += BS + 'x%02X' % c
            prev_hex = True
    return QUOTE + out + QUOTE


# Portuguese (Brazil), the language the game never had (src/am_lang_game.c): en -> pt
PT = {
    "video": "vídeo", "controls": "controles", "ok": "ok", "back": "voltar", "play": "jogar",
    "close": "fechar", "back to game": "voltar ao jogo", "quit game": "sair do jogo",
    "restore defaults": "teclas padrão", "DRIVING": "PILOTAGEM", "CAR & CAMERA": "CARRO E CÂMERA",
    "MENUS": "MENUS",
    "render scale": "escala de render", "screen shape": "formato da tela", "race display": "painel de corrida",
    "anti-aliasing": "antisserrilhado", "texture filtering": "filtro de texturas", "hi-res textures": "texturas HD",
    "picture scaling": "escala da imagem", "display": "tela", "vsync": "vsync", "language": "idioma",
    "keyboard play": "jogar no teclado", "unlock everything": "desbloquear tudo",
    "match display": "igual à tela", "auto  desktop": "auto  monitor", "4:3  original": "4:3  original", "screen edges": "bordas",
    "centered": "centralizado", "off": "não", "on": "sim", "smooth": "suave", "sharp pixels": "pixels nítidos",
    "window": "janela", "fullscreen": "tela cheia",
    "accelerator": "acelerador", "brake": "freio", "emergency brake": "freio de mão",
    "steer left": "virar à esquerda", "steer right": "virar à direita", "up shift": "subir marcha",
    "down shift": "reduzir marcha", "rear view": "visão traseira", "change view": "mudar visão",
    "hazard lights": "pisca-alerta", "horn": "buzina", "start / pause": "início / pausa",
    "menu up": "menu acima", "menu down": "menu abaixo", "menu left, steer": "menu ←, virar",
    "menu right, steer": "menu →, virar",
    "Match display picks the multiple of the Xbox's 640x480 that suits your screen. Higher is sharper; costs GPU only.":
        "Igual à tela escolhe o múltiplo dos 640x480 do Xbox que combina com sua tela. Mais alto, mais nítido; "
        "só usa a GPU.",
    "Auto matches your desktop. Widescreen shows more track at the sides (Hor+); 4:3 is the original.":
        "Auto segue sua área de trabalho. Em widescreen você vê mais pista nas laterais (Hor+); 4:3 é o original.",
    "Where a wide screen puts position, times, laps and the course map.":
        "Onde uma tela larga mostra a posição, os tempos, as voltas e o mapa.",
    "SMAA smooths jagged edges on cars, road lines and poles. Ultra catches the most.":
        "O SMAA suaviza as bordas serrilhadas de carros, faixas e postes. Ultra corrige mais.",
    "Anisotropic filtering: a sharper road and walls at a slant.":
        "Filtro anisotrópico: pista e muros mais nítidos em ângulo.",
    "Uses the texture pack in the textures folder next to the game, if there is one.":
        "Usa o pacote de texturas da pasta textures ao lado do jogo, se houver.",
    "How the picture is fitted to the screen: smooth, or sharp square pixels.":
        "Como a imagem se ajusta à tela: suave ou pixels quadrados nítidos.",
    "Borderless fullscreen on the monitor the window is on. Alt+Enter or F11 also switch.":
        "Tela cheia sem bordas no monitor da janela. Alt+Enter ou F11 também alternam.",
    "Shows each frame on the monitor's refresh: no tearing. Off shows frames as they are ready.":
        "Mostra cada quadro na atualização do monitor: sem cortes. Com não, assim que ficam prontos.",
    "The game's text: messages, help and Xbox Live screens. The menus' picture labels stay English.":
        "O texto do jogo: mensagens, ajuda e telas do Xbox Live. Os rótulos em imagem dos menus continuam em inglês.",
    "Drive with the keys below. A controller works alongside it either way.":
        "Dirija com as teclas abaixo. Um controle funciona junto em qualquer caso.",
    "Every course and car, the secret ones too, and every tuning level. Your save's own progress is kept.":
        "Todas as pistas e carros, os secretos também, e todos os níveis de ajuste. O progresso do seu save é mantido.",
    "Left and right switch pages. Down picks a setting.":
        "Esquerda e direita trocam de página. Para baixo escolhe um ajuste.",
    " (Next start.)": " (Próximo início.)",
    "Close the menu and carry on. F1 or Esc also closes it.":
        "Fecha o menu e continua o jogo. F1 ou Esc também fecham.",
    "Save and start Auto Modellista.": "Salva e inicia o Auto Modellista.",
    "Leave Auto Modellista. Asks once more.": "Sai do Auto Modellista. Pede confirmação.",
    "Close this window. Everything is saved already.": "Fecha esta janela. Tudo já está salvo.",
    "Put every key back the way it came.": "Volta todas as teclas ao padrão.",
    "Every key is back to its default.": "Todas as teclas voltaram ao padrão.",
    "Cleared.": "Apagado.", "Saved.": "Salvo.", "Music:": "Música:",
    "Could not save automodellista.ini.": "Não foi possível salvar automodellista.ini.",
    "Saved. The %s changes the next time you start the game.":
        "Salvo. %s muda na próxima vez que você iniciar o jogo.",
    "%s. Enter or a click: press the new key. Right-click or Delete clears it.":
        "%s. Enter ou um clique: pressione a nova tecla. Clique direito ou Delete a apaga.",
    "Press the key for %s. Esc cancels, Delete clears.": "Pressione a tecla para %s. Esc cancela, Delete apaga.",
    "%s now does %s.": "%s agora faz %s.",
    "%s now does this. It no longer does %s.": "%s agora faz isto. Não faz mais %s.",
    "That key stays with the menu (Esc, F1, F11, Delete). Pick another.":
        "Essa tecla é do menu (Esc, F1, F11, Delete). Escolha outra.",
    "quit": "sair", "no": "não", "yes": "sim", "Quit Auto Modellista?": "Sair do Auto Modellista?",
    "Restart now for the new language?": "Reiniciar agora no novo idioma?",
    "No: it changes the next time you start.": "Não: muda na próxima vez que iniciar.",
}


def main():
    seen = set()
    lines = ['/* Generated by tools/lang/make_lang_table.py: edit that, not this. UTF-8.',
             ' * { English, { Spanish, French, German, Italian, Japanese, Portuguese } } */']
    for en, tr in ROWS:
        assert en not in seen, en
        seen.add(en)
        assert len(tr) == 5, en
        assert en in PT, ('no Portuguese', en)
        tr = tuple(tr) + (PT[en],)
        for t in tr:
            assert t is None or t.count('%s') == en.count('%s'), (en, t)
        lines.append('{ %s,' % lit(en))
        lines.append('  { %s } },' % ', '.join(lit(t) for t in tr))
    out = ROOT / 'src' / 'am_lang_table.h'
    out.write_text('\n'.join(lines) + '\n', encoding='ascii', newline='\n')
    print(f'{len(ROWS)} rows -> {out}')


if __name__ == '__main__':
    main()
