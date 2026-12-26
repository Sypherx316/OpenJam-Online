"""Spanish text for players whose game or browser is in Spanish. The server's logic stays in English."""
import re


def wants_spanish(value):
    """`value`: the game's "lang" field or a browser's Accept-Language header (the first language wins)."""
    return str(value or "").split(",")[0].strip().lower().startswith("es")


# Whole messages (game notices and web page status lines).
MESSAGES = {
    "Username: 3 to 15 letters, numbers or _, starting with a letter.":
        "Usuario: de 3 a 15 letras, números o _, empezando por una letra.",
    "Password: 8 to 64 characters.": "Contraseña: de 8 a 64 caracteres.",
    "That email address is not valid.": "Ese correo no es válido.",
    "That username or email is not available.": "Ese usuario o correo no está disponible.",
    "Too many codes sent. Try again later.": "Se enviaron demasiados códigos. Inténtalo más tarde.",
    "That code expired. Create the account again.": "Ese código caducó. Crea la cuenta otra vez.",
    "Too many wrong codes. Create the account again.": "Demasiados códigos erróneos. Crea la cuenta otra vez.",
    "Wrong code.": "Código incorrecto.",
    "You can only message your friends.": "Solo puedes escribir a tus amigos.",
    "Wait a moment before sending again.": "Espera un momento antes de volver a enviar.",
    "You left the room.": "Saliste de la sala.",
    "You are not in a room.": "No estás en una sala.",
    "Slow down.": "Más despacio.",
    "Only the leader can change access.": "Solo el líder puede cambiar el acceso.",
    "Player not found.": "Jugador no encontrado.",
    "You have them blocked.": "Tienes bloqueado a ese jugador.",
    "You need to be friends first.": "Primero tienen que ser amigos.",
    "The room is full.": "La sala está llena.",
    "That invitation has expired.": "Esa invitación caducó.",
    "Invitation declined.": "Invitación rechazada.",
    "You joined the room.": "Entraste a la sala.",
    "That person is not in a room.": "Esa persona no está en una sala.",
    "You are already in that room.": "Ya estás en esa sala.",
    "That room is private: you need an invitation.": "Esa sala es privada: necesitas una invitación.",
    "You were removed from that room: you need an invitation.": "Te sacaron de esa sala: necesitas una invitación.",
    "Only the leader can kick.": "Solo el líder puede expulsar.",
    "That person is not in the room.": "Esa persona no está en la sala.",
    "Done.": "Listo.",
    "You are already friends.": "Ya son amigos.",
    "There is no request.": "No hay ninguna solicitud.",
    "The invitation could not be sent.": "No se pudo enviar la invitación.",
    "You both need to sign in from the game and invite again.":
        "Los dos deben entrar desde el juego y volver a invitar.",
    "Done. Both of you start Quick Match in the game.": "Listo. Entren los dos a Partida rápida en el juego.",
    "The room is now private: invitation only.": "La sala ahora es privada: solo con invitación.",
    "The room is now public.": "La sala ahora es pública.",
    "Saved.": "Guardado.",
    "Too many attempts. Wait a few minutes.": "Demasiados intentos. Espera unos minutos.",
    "Account created. Now download your game file below.": "Cuenta creada. Ahora descarga abajo tu archivo del juego.",
    "Wrong username or password.": "Usuario o contraseña incorrectos.",
    "Wrong invite code.": "Código de invitación incorrecto.",
    "You must be 13 or older and accept the privacy policy.":
        "Debes tener 13 años o más y aceptar la política de privacidad.",
    "The passwords do not match.": "Las contraseñas no coinciden.",
    "Enter your email.": "Escribe tu correo.",
    "Account deleted.": "Cuenta borrada.",
    "Wrong password. Nothing was deleted.": "Contraseña incorrecta. No se borró nada.",
    "Wrong password. Email not changed.": "Contraseña incorrecta. El correo no cambió.",
    "That email address is not available.": "Ese correo no está disponible.",
    "Email saved.": "Correo guardado.",
}

# Messages that carry a player's name.
PATTERNS = [(re.compile(pattern), spanish) for pattern, spanish in (
    (r"(\w+) is offline\.", "{} no está conectado."),
    (r"Message sent to (\w+)\.", "Mensaje enviado a {}."),
    (r"(\w+) is already in the room\.", "{} ya está en la sala."),
    (r"Room invitation sent to (\w+)\.", "Invitación a la sala enviada a {}."),
    (r"(\w+) is now blocked\.", "{} quedó bloqueado."),
    (r"Request sent to (\w+)\.", "Solicitud enviada a {}."),
    (r"Invitation to your Arena sent to (\w+)\.", "Invitación a tu Arena enviada a {}."),
    (r"Invitation sent to (\w+)\.", "Invitación enviada a {}."),
    (r"Joining (\w+)'s Arena\.", "Entrando a la Arena de {}."),
    (r"(\w+) left\.", "{} salió."),
    (r"(\w+) disconnected\.", "{} se desconectó."),
    (r"(\w+) was removed\.", "{} fue expulsado."),
    (r"(\w+) is now the leader\.", "{} es ahora el líder."),
    (r"(\w+) joined\.", "{} entró."),
)]


def message(text):
    """A message in Spanish; unknown text (a player's own words) is returned as it is."""
    if text in MESSAGES:
        return MESSAGES[text]
    for pattern, spanish in PATTERNS:
        match = pattern.fullmatch(text)
        if match:
            return spanish.format(*match.groups())
    return text


def game_line(line):
    """One line of the reply to the game: notices (M) and room system lines (C with sender *)."""
    fields = line.split("\t")
    if fields[0] == "M" and len(fields) == 2:
        fields[1] = message(fields[1])
    elif fields[0] == "C" and len(fields) == 4 and fields[2] == "*":
        fields[3] = message(fields[3])
    return "\t".join(fields)


# Fixed pieces of the web page, with enough markup around them that no player's data can match.
WEB = [
    ("<html lang=en>", "<html lang=es>"),
    ("One account for online play, friends and rooms</p>", "Una cuenta para jugar online, amigos y salas</p>"),
    ("<div>Arcade Basketball</div>", "<div>Baloncesto arcade</div>"),
    ("<div>Arcade Baseball</div>", "<div>Béisbol arcade</div>"),
    ("<small>Online now</small>", "<small>Ya disponible</small>"),
    ("<small>Coming soon</small>", "<small>Próximamente</small>"),
    (">Privacy</a> · Independent fan project. Not affiliated with or endorsed by any game publisher or sports league.",
     ">Privacidad</a> · Proyecto independiente de aficionados. Sin relación ni respaldo de ninguna editora de juegos "
     "o liga deportiva."),
    ("<h2>Sign in</h2>", "<h2>Entrar</h2>"),
    (">Sign in</button>", ">Entrar</button>"),
    ("<h2>Create account</h2>", "<h2>Crear cuenta</h2>"),
    (">Create account</button>", ">Crear cuenta</button>"),
    ("<label>Username (3 to 15)<", "<label>Usuario (de 3 a 15)<"),
    ("<label>Username<", "<label>Usuario<"),
    ("<label>Email<", "<label>Correo<"),
    ("<label>Password (8 or more)<", "<label>Contraseña (8 o más)<"),
    ("<label>Password<", "<label>Contraseña<"),
    ("<label>Repeat password<", "<label>Repite la contraseña<"),
    ("<label>Invite code<", "<label>Código de invitación<"),
    ("I am 13 or older and accept the <a href=/web/privacy>privacy policy</a>",
     "Tengo 13 años o más y acepto la <a href=/web/privacy>política de privacidad</a>"),
    ("This connection is not encrypted: use a password you do not use anywhere else.",
     "Esta conexión no está cifrada: usa una contraseña que no uses en ningún otro sitio."),
    ("<h2>Check your email</h2><p>We sent a code to ", "<h2>Revisa tu correo</h2><p>Enviamos un código a "),
    ("</b>. Look in spam too.</p>", "</b>. Mira también en el correo no deseado.</p>"),
    ("<label>Code<", "<label>Código<"),
    (">Confirm</button>", ">Confirmar</button>"),
    (">Start again</a>", ">Empezar de nuevo</a>"),
    ("<h2>Privacy policy</h2><p>This server stores only what online play needs:</p>",
     "<h2>Política de privacidad</h2><p>Este servidor guarda solo lo necesario para jugar online:</p>"),
    ("<li>A hashed game key, if you download your game file.</li>",
     "<li>Una clave de juego cifrada (hash), si descargas tu archivo del juego.</li>"),
    ("<li>Your username and email address (used to send your sign-up code).</li>",
     "<li>Tu usuario y tu correo (para enviarte el código de registro).</li>"),
    ("<li>A salted hash of your password, never the password itself.</li>",
     "<li>Un hash con sal de tu contraseña, nunca la contraseña.</li>"),
    ("<li>Your in-game player ID, last IP address and last sign-in time.</li>",
     "<li>Tu identificador de jugador, tu última dirección IP y la hora de tu último acceso.</li>"),
    ("<li>Your friends, friend requests, blocked players and recent players.</li>",
     "<li>Tus amigos, solicitudes, jugadores bloqueados y jugadores recientes.</li>"),
    ("<p>The server owner and co-administrators can see your username, email, IP address and country.</p>",
     "<p>El dueño del servidor y los coadministradores pueden ver tu usuario, correo, dirección IP y país.</p>"),
    ("<p>Room chat is kept in memory only and is lost when the server restarts. Server logs are used to fix "
     "problems and to count players by country. Your data is not sold or shared.</p>",
     "<p>El chat de las salas solo se guarda en memoria y se pierde al reiniciar el servidor. Los registros del "
     "servidor se usan para corregir fallos y contar jugadores por país. Tus datos no se venden ni se comparten.</p>"),
    ("<p>You can delete your account at any time from your account page. Daily backups are removed after ",
     "<p>Puedes borrar tu cuenta en cualquier momento desde tu página. Las copias diarias se eliminan a los "),
    (" days.</p>", " días.</p>"),
    ("<p>You must be 13 or older to create an account.</p>", "<p>Debes tener 13 años o más para crear una cuenta.</p>"),
    (">Back</a></p>", ">Volver</a></p>"),
    ("<p>Hi, <b>", "<p>Hola, <b>"),
    (">Sign out</button>", ">Cerrar sesión</button>"),
    (">Admin: players and countries</a>", ">Administración: jugadores y países</a>"),
    (">Match with ", ">Partida con "),
    ("you are both ready. Start a quick match in the game.", "los dos están listos. Entren a Partida rápida en el juego."),
    ("waiting for a reply.", "esperando respuesta."),
    (">Cancel</button>", ">Cancelar</button>"),
    ("<h2>Game invites</h2>", "<h2>Invitaciones a jugar</h2>"),
    (">Play</button>", ">Jugar</button>"),
    ("<h2>Friend requests</h2>", "<h2>Solicitudes de amistad</h2>"),
    (">Accept</button>", ">Aceptar</button>"),
    (">Decline</button>", ">Rechazar</button>"),
    ("<h2>Friends</h2>", "<h2>Amigos</h2>"),
    (">Invite to play</button>", ">Invitar a jugar</button>"),
    (">Remove</button>", ">Quitar</button>"),
    ("<li>No friends yet.</li>", "<li>Todavía no tienes amigos.</li>"),
    ("<h2>Recent players</h2>", "<h2>Jugadores recientes</h2>"),
    (">Add friend</button>", ">Agregar amigo</button>"),
    ("<h2>Find a player</h2>", "<h2>Buscar un jugador</h2>"),
    ("placeholder=Username>", "placeholder=Usuario>"),
    (">Send request</button>", ">Enviar solicitud</button>"),
    ("<h2>Your game file</h2><p>Download it and put it in the game folder, replacing openjam_online.ini. "
     "The same file works on all your devices. Downloading again makes a new game key and the old file stops "
     "working.</p>",
     "<h2>Tu archivo del juego</h2><p>Descárgalo y ponlo en la carpeta del juego, reemplazando openjam_online.ini. "
     "El mismo archivo sirve en todos tus equipos. Si lo descargas otra vez se crea una clave nueva y el archivo "
     "anterior deja de funcionar.</p>"),
    (">Download openjam_online.ini</button>", ">Descargar openjam_online.ini</button>"),
    ("<h2>Email</h2>", "<h2>Correo</h2>"),
    (">No email yet.</p>", ">Todavía sin correo.</p>"),
    ("<label>New email<", "<label>Correo nuevo<"),
    ("<label>Your password<", "<label>Tu contraseña<"),
    (">Save email</button>", ">Guardar correo</button>"),
    ("<h2>Delete my account</h2><p>Removes your username, email, friends and requests. This cannot be undone.</p>",
     "<h2>Borrar mi cuenta</h2><p>Elimina tu usuario, correo, amigos y solicitudes. No se puede deshacer.</p>"),
    ("<label>Type your password to confirm<", "<label>Escribe tu contraseña para confirmar<"),
    (">Delete forever</button>", ">Borrar para siempre</button>"),
]


def web(page):
    for english, spanish in WEB:
        page = page.replace(english, spanish)
    return page


def code_mail(code, minutes, spanish):
    """(subject, text) of the sign-up code e-mail."""
    if spanish:
        return ("Tu código de OpenJam",
                f"Tu código es {code}\n\nCaduca en {minutes} minutos. Si no lo pediste, ignora este correo.\n")
    return ("Your OpenJam code",
            f"Your code is {code}\n\nIt expires in {minutes} minutes. If you did not ask for it, ignore this email.\n")
