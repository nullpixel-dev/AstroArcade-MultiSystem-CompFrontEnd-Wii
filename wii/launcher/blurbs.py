# Years, blurbs and signature moves for the launcher's info screen (games without an entry get a plain line)
YEARS = {"armwar": 1994, "captcomm": 1991, "ffightae": 2022, "daimakair": 1988, "mbombrd": 1993, "ringdest": 1994, "slammast": 1993, "avsp": 1994, "cybots": 1995, "dimahoo": 2000, "dino": 1993, "dstlk": 1994, "gigawing": 1999, "hsf2": 2004, "msh": 1995,
         "mshvsf": 1997, "mvsc": 1998, "nwarr": 1995, "pocket_fighter": 1997, "progear": 2001, "punisher": 1993, "puzzle_fighter": 1996,
         "sf2": 1991, "sf2ce": 1992, "sf2hf": 1992, "sf2hf_csl": 1992, "sf2hf_cslr": 1992, "sfa": 1995, "sfa2": 1996, "sfa3": 1998,
         "sfz2al": 1996, "ssf2": 1993, "ssf2t": 1994, "vampire_savior": 1997, "vhunt2": 1997, "vsav2": 1997, "vsav_definitive": 1997,
         "xmcota": 1994, "xmvsf": 1996}
BLURBS = {
 "ffight": {"desc": "Mayor Haggar, Cody and Guy battle the Mad Gear Gang across Metro City to rescue Jessica.",
   "moves": [("Double Lariat / Hurricane Kick", "Attack + Jump"), ("Piledriver (Haggar)", "Grab, Jump, Attack"), ("Knee Bash (Cody)", "Grab, Up/Down + Attack"), ("Wall Jump Kick (Guy)", "Jump at wall, Attack")]},
 "ghouls": {"desc": "Sir Arthur returns to rescue Princess Prin-Prin's soul from Lucifer, with magic armour and weapon spells.",
   "moves": [("Up / Down Throw", "Up or Down (air) + Attack"), ("Armour Magic Charge", "Hold Attack, release"), ("Rapid Fire", "Tap Attack")]},
 "punisher": {"desc": "Frank Castle and Nick Fury take on the Kingpin with firearms, grenades and street weapons.",
   "moves": [("Quick Draw Shot", "Automatic when enemies draw"), ("Grenade Toss", "Jump + Attack, standing"), ("Izuna Drop", "Grab, Jump, Attack")]},
 "dino": {"desc": "Jack Tenrec and Hannah Dundee protect the dinosaurs from the Black Marketeers, with driving stages.",
   "moves": [("Spiral Uppercut", "Down, Up + Attack"), ("Dash Tackle", "Forward, Forward + Attack"), ("Desperation Spin", "Attack + Jump")]},
 "mvsc": {"desc": "2-on-2 crossover tag-team action with Variable Cross team-ups, assists and screen-filling Hyper Combos.",
   "moves": [("Hyper Combo", "Down, Fwd + 2 Punches or Kicks"), ("Variable Cross", "Down, Back + HP + HK"), ("Tag Switch", "HP + HK"), ("Partner Assist", "MP + MK")]},
 "sfa3": {"desc": "Pick A-ISM, V-ISM or X-ISM across a 28-fighter roster with Guard Crush gauges and Dramatic Battles.",
   "moves": [("Shinku Hadoken", "Down, Fwd x2 + Punch"), ("Custom Combo (V-ISM)", "Same Punch + Kick"), ("Alpha Counter", "Block, Fwd + Punch + Kick"), ("Air Recovery", "2 Punches in the air")]},
 "dstlk": {"desc": "Gothic monster combat with chain combos, air blocking and EX specials featuring Morrigan, Demitri and Felicia.",
   "moves": [("Soul Fist", "Down, Fwd + Punch"), ("Chain Combo", "Light, Medium, Heavy"), ("EX Special", "Special + two buttons")]},
 "avsp": {"desc": "Predator Warrior, Predator Hunter, Major Schaefer and Linn Kurosawa fight to end a Xenomorph infestation.",
   "moves": [("Ranged Attack", "Shoot button"), ("Rising Slash", "Down, Up + Attack"), ("Smart-Bomb Pulse", "Attack + Jump")]},
 "armwar": {"desc": "Capcom's mech beat-'em-up: up to four pilots in giant fighting machines battle through ruined cities, merging parts into new forms.",
   "moves": [("Attack", "Attack button"), ("Jump", "Jump button"), ("Weapon", "Weapon button")]},
 "captcomm": {"desc": "Captain Commando, Ginzu, Mack and Baby Head fight Scumocide's gang across a futuristic Metro City, up to four players at once.",
   "moves": [("Attack", "Attack button"), ("Jump", "Jump button"), ("Special", "Attack + Jump")]},
 "slammast": {"desc": "Capcom's 1993 pro-wrestling brawler: Haggar and a roster of grapplers fight in the ring and out of it, up to four at once.",
   "moves": [("Attack", "Attack button"), ("Jump", "Jump button"), ("Grapple", "Close in + Attack")]},
 "mbombrd": {"desc": "Muscle Bomber Duo: Ultimate Team Battle, Capcom's tag-team wrestling brawler, up to four players at once.",
   "moves": [("Attack", "Attack button"), ("Jump", "Jump button"), ("Tag Partner", "Tag in")]},
 "ringdest": {"desc": "Ring of Destruction: Slammasters II, Capcom's one-on-one wrestling fighter with a roster of Slam Masters.",
   "moves": [("Punch", "Punch buttons"), ("Kick", "Kick buttons"), ("Throw", "Close in + Punch")]},
 "daimakair": {"desc": "The Japanese release of Ghouls 'n Ghosts, Daimakaimura (resale version): Arthur fights through demon-filled stages to save the princess.",
   "moves": [("Fire", "Fire button"), ("Jump", "Jump button"), ("Armor", "Pick up armor")]},
 "ffightae": {"desc": "Arcade Atavism's Final Fight Anniversary Edition for the CPS-2: QSound stereo, three players with a palette each, no sprite flicker or slowdown, randomised enemy colours and names, friendly fire and settings on a software DIP screen, and re-recorded three-player demos.",
   "moves": [("Attack", "Attack button"), ("Jump", "Jump button"), ("Special", "Attack + Jump")]},
 "progear": {"desc": "A CAVE steampunk shooter where enemy bullets turn into showers of jewels.",
   "moves": [("Rapid Shot", "Tap Fire"), ("Focus Laser", "Hold Fire"), ("Jewel Cancel Bomb", "Bomb button")]},
 "sf2": {"desc": "The 1991 original that started the fighting-game boom: eight World Warriors and four bosses.",
   "moves": [("Hadoken", "Down, Fwd + Punch"), ("Shoryuken", "Fwd, Down, Fwd + Punch"), ("Sonic Boom", "Charge Back, Fwd + Punch"), ("Spinning Bird Kick", "Charge Down, Up + Kick")]},
 "puzzle_fighter": {"desc": "Falling-gem puzzle battles starring chibi Capcom fighters: build gem blocks, then smash them with crash gems.",
   "moves": [("Rotate Gems", "Punch buttons"), ("Fast Drop", "Down"), ("Crash Gem", "Match its colour")]},
}

for _n, _b in (("mshvsfu", "mshvsf"), ("sfz2alj", "sfz2al"), ("sfz3j", "sfa3"), ("sfa3max", "sfa3"), ("ssf2te", "ssf2t")):
    YEARS[_n] = YEARS[_b]
    if _b in BLURBS: BLURBS[_n] = BLURBS[_b]

BLURBS["ffex"] = dict(BLURBS["ffight"], desc="Final Fight with the Sega CD opening and extended ending added as native arcade scenes, plus a hidden stage select.")

BLURBS["cybotsex"] = dict(BLURBS.get("cybots", {}), desc="Cyberbots with a story mode, a new English dub and extra arcade content added to the CPS-2 fighter.")
YEARS["cybotsex"] = YEARS.get("cybots", 1995)

BLURBS["mshex"] = dict(BLURBS.get("msh", {}), desc="Marvel Super Heroes EX adds a free-play Console mode (Versus, Training), 13 playable fighters including Doctor Doom, Thanos and Anita, and four colors each. Arcade Patches rc2.")
YEARS["mshex"] = YEARS.get("msh", 1995)

BLURBS["dstlkex"] = dict(BLURBS.get("dstlk", {}), desc="Darkstalkers: The Night Warriors EX adds a Console mode (Arcade, Versus, Training), playable Huitzil and Pyron, and eight palettes for every fighter. Arcade Patches rc1.")
YEARS["dstlkex"] = YEARS.get("dstlk", 1994)

BLURBS["mshvsfex"] = dict(BLURBS.get("mshvsf", {}), desc="Marvel Super Heroes vs. Street Fighter EX adds Norimaro, Cyber-Akuma and Apocalypse, any two fighters as a team, hidden versions on Start, extra colors and speeds, and a Console mode. Arcade Patches rc7.")
YEARS["mshvsfex"] = YEARS.get("mshvsf", 1997)

BLURBS["sfaex"] = dict(BLURBS.get("sfa", {}), desc="Street Fighter Alpha EX adds Akuma, Dan, M. Bison and Random to the select screen with six colors each, plus a Console mode with Versus, Training, Dramatic Battle and Survival. Arcade Patches rc5.")
YEARS["sfaex"] = YEARS.get("sfa", 1995)

BLURBS["sfa2ex"] = dict(BLURBS.get("sfz2al", {}), desc="Street Fighter Alpha 2 EX adds Cammy and Random, EX Akuma and EX Cammy, every secret unlocked from the start, and a Console mode with Training, Dramatic Battle and Survival. Arcade Patches rc6.")
YEARS["sfa2ex"] = YEARS.get("sfz2al", 1996)

BLURBS["ssf2ex"] = dict(BLURBS.get("ssf2t", {}), desc="Super Street Fighter II EX adds Akuma, Shin Akuma and Ten Akuma, a random select, the bonus stages, two extra colors per fighter, modern move names and a Console mode. Arcade Patches rc15.")
YEARS["ssf2ex"] = YEARS.get("ssf2t", 1994)

BLURBS["xmvsfex"] = dict(BLURBS.get("xmvsf", {}), desc="X-Men vs. Street Fighter EX keeps the arcade tag-team game and adds a home-version style Console mode with Versus and Training, a playable Apocalypse, Akuma, extra colors and English text. Arcade Patches rc2.")
YEARS["xmvsfex"] = YEARS.get("xmvsf", 1996)

BLURBS["nw2arr"] = dict(BLURBS.get("vhunt2", {}), desc="Night Warriors 2 Arrange backports the PS2 collection's Arrange edition of Vampire Hunter 2: playable Jedah, Lilith, Q-Bee, B.B. Hood and Dee, the Arrange system and NIGHTMARE difficulty. Arcade Patches rc6.")
YEARS["nw2arr"] = YEARS.get("vhunt2", 1997)
BLURBS["vsav_arrange"] = dict(BLURBS.get("vsavj", {}), desc="Vampire Savior Arrange backports the Arrange edition from the PS2 collection: Donovan, Huitzil, Pyron and Dee return to the roster, with the Arrange game changes and a roulette select. Arcade Patches rc7.")
YEARS["vsav_arrange"] = YEARS.get("vsavj", 1997)

YEARS["mvscu"] = YEARS["mvsc"]
if "mvsc" in BLURBS: BLURBS["mvscu"] = BLURBS["mvsc"]

YEARS["mvsca"] = YEARS["mvsc"]
if "mvsc" in BLURBS: BLURBS["mvsca"] = BLURBS["mvsc"]

BLURBS["cybotsex"]["desc"] = "Cyberbots EX adds a story mode, extra arcade content and an English dub to the CPS-2 mech fighter, built from the Saturn and PlayStation versions. Arcade Patches fan patch."
BLURBS["ffex"]["desc"] = "Final Fight EX adds the Sega CD opening and extended ending as arcade scenes, the arranged CD soundtrack and a hidden stage select. Arcade Patches fan patch."
BLURBS["sfa3max"] = dict(BLURBS.get("sfa3", {}), desc="Street Fighter Alpha 3 MAX brings Eagle, Maki, Yun and Ingrid to the arcade game with their endings and voices, the PSP's life bar colors and special round intros. Arcade Patches rc2.")
YEARS["sfa3max"] = YEARS.get("sfa3", 1998)
BLURBS["dstlkcex"] = dict(BLURBS.get("dstlk", {}), desc="Darkstalkers Chronicle EX puts all five Darkstalkers arcade games in one: each with its own stages, music, endings and fighters, with the collection's recorded scenes and music. Arcade Patches rc1.")
YEARS["dstlkcex"] = 1994
BLURBS["hsf2ex"] = dict(BLURBS.get("hsf2", {}), desc="Hyper Street Fighter II EX puts every Street Fighter II's arcade mode in one, from World Warrior to Ultra, with Evil Ryu, Violent Ken, Shin and Ten Akuma, every stage, and a console mode with Versus and Training. Arcade Patches rc1.")
YEARS["hsf2ex"] = 2026
