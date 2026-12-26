# Internet server with accounts

## Install it (Linux server with Python 3)
1. Copy `openjam_server.py blaze.py relay.py accounts.py voice.py i18n.py start_server.sh` to a folder.
2. Open in the firewall:
   - TCP: 36000, 42124, 42128, 8008, 8999, 9988, 10443, 17502
   - UDP: 3659, 3661 (voice)
3. `sh start_server.sh <public IP>` - prints the invitation code.

On Ubuntu or Debian, `sh install_vps.sh [public IP]` installs it as a service instead (open UDP 3661 too if you
want voice). Do not use `--trace-ip` or `--capture-udp`. Data lives in `accounts.db` (SQLite) and
`invite.txt`; stop the server before copying them.

## Each player
1. Go to `http://<IP>:36000/web` and create an account with the invitation code.
   If the server has a mail account set up (`python3 accounts.py`), sign-up asks for an email and sends a code
   instead. Signed-in players can download a ready `openjam_online.ini` from the page (use HTTPS).
2. In the game folder, `openjam_online.ini`:

       server=<IP>
       port=36000
       usuario=YourUsername
       clave=YourPassword

3. Start the game. `usuario` and `clave` are the username and password of that account.

## Friends
On the web page: search by username, send a request, accept, and "Invite to play".
When the other player accepts, both start Quick Match and are only matched with each other (30 minutes).

## Friends and rooms inside the game
F8 (or RB+X on the main menu) opens the panel: accept, decline, invite, add someone you played with recently,
type a username, and use rooms and chat.

## Delete the account
At the bottom of the web page: "Delete my account" (asks for the password). The user, friends and requests are
deleted; the name becomes free.

## Limits
- No HTTPS: the password travels unencrypted. A public service needs a domain and HTTPS.
- Two homes playing several matches at once from the same public IP could get mixed up.
- No statistics are stored.
