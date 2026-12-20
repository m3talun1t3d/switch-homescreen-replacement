/* ============================================================================
   MONOLITH NX — Clean Consumer Catalog, Procedural Game Art & Built-In LAN Installer
   Zero technical jargon, zero third-party Russian app dependencies.
   ============================================================================ */

window.MonolithNX = (() => {
  // Bespoke 16:9 atmospheric widescreen key-art per title (100% offline SVG)
  function makeBackdropSvg(cfg) {
    const { c1, c2, c3, accent, motif } = cfg.art;
    let scene = '';

    if (motif === 'skyislands') {
      scene = `
        <circle cx="1360" cy="240" r="185" fill="${accent}" opacity="0.22"/>
        <circle cx="1360" cy="240" r="95" fill="#fef3c7" opacity="0.48"/>
        <path d="M1070 345 L1215 288 L1350 315 L1295 390 L1145 378 Z" fill="#1e293b" opacity="0.88"/>
        <path d="M1100 345 L1215 288 L1330 315 L1215 328 Z" fill="${accent}" opacity="0.68"/>
        <path d="M1395 248 L1530 206 L1650 238 L1568 308 L1452 288 Z" fill="#0f172a" opacity="0.85"/>
        <path d="M840 435 L965 395 L1050 426 L985 475 L888 462 Z" fill="#1e293b" opacity="0.72"/>
        <path d="M0 785 Q460 635 940 725 T1920 645 L1920 1080 L0 1080 Z" fill="#06121b" opacity="0.9"/>
        <path d="M720 825 Q1180 535 1620 695 T1920 615 L1920 1080 L720 1080 Z" fill="#040b12" opacity="0.95"/>
        <g opacity="0.45" stroke="${accent}" stroke-width="2" fill="none">
          <circle cx="1360" cy="240" r="132" stroke-dasharray="12 10"/>
          <circle cx="1360" cy="240" r="220" stroke-dasharray="6 18"/>
        </g>`;
    } else if (motif === 'cyberlab') {
      scene = `
        <g opacity="0.24" stroke="${accent}" stroke-width="1.5">
          <line x1="900" y1="0" x2="1450" y2="1080"/>
          <line x1="1100" y1="0" x2="1650" y2="1080"/>
          <line x1="1300" y1="0" x2="1850" y2="1080"/>
          <line x1="700" y1="260" x2="1920" y2="260"/>
          <line x1="700" y1="480" x2="1920" y2="480"/>
          <line x1="700" y1="700" x2="1920" y2="700"/>
        </g>
        <polygon points="1320,160 1560,280 1560,560 1320,680 1080,560 1080,280" fill="none" stroke="${accent}" stroke-width="4" opacity="0.5"/>
        <polygon points="1320,210 1510,305 1510,535 1320,630 1130,535 1130,305" fill="${c2}" opacity="0.45"/>
        <circle cx="1320" cy="420" r="112" fill="${accent}" opacity="0.26"/>
        <circle cx="1320" cy="420" r="48" fill="#ef4444" opacity="0.85"/>
        <circle cx="1320" cy="420" r="18" fill="#ffffff" opacity="0.95"/>`;
    } else if (motif === 'odyssey') {
      scene = `
        <circle cx="1440" cy="290" r="215" fill="#ef4444" opacity="0.26"/>
        <circle cx="1440" cy="290" r="128" fill="#fbbf24" opacity="0.32"/>
        <path d="M980 760 L1140 310 L1270 760 Z" fill="#1e1b4b" opacity="0.72"/>
        <path d="M1220 760 L1440 240 L1660 760 Z" fill="#312e81" opacity="0.68"/>
        <path d="M1500 760 L1710 370 L1910 760 Z" fill="#1e1b4b" opacity="0.82"/>
        <ellipse cx="1380" cy="460" rx="235" ry="38" fill="none" stroke="#fde047" stroke-width="5" opacity="0.62" transform="rotate(-14 1380 460)"/>
        <circle cx="1160" cy="240" r="26" fill="#fde047" opacity="0.82"/>
        <circle cx="1640" cy="190" r="18" fill="#38bdf8" opacity="0.78"/>`;
    } else if (motif === 'hollow') {
      scene = `
        <ellipse cx="1340" cy="400" rx="345" ry="345" fill="${accent}" opacity="0.14"/>
        <path d="M1190 250 C1190 150 1265 130 1280 215 C1310 190 1370 190 1400 215 C1415 130 1490 150 1490 250 C1490 360 1430 430 1340 430 C1250 430 1190 360 1190 250 Z" fill="#e2e8f0" opacity="0.9"/>
        <ellipse cx="1290" cy="315" rx="22" ry="34" fill="#05070c"/>
        <ellipse cx="1390" cy="315" rx="22" ry="34" fill="#05070c"/>
        <path d="M1240 430 L1440 430 L1490 760 L1190 760 Z" fill="#0f172a" opacity="0.92"/>
        <g fill="#bae6fd" opacity="0.65">
          <circle cx="1050" cy="260" r="5"/><circle cx="1610" cy="310" r="7"/>
          <circle cx="1540" cy="520" r="4"/><circle cx="1120" cy="540" r="6"/>
        </g>`;
    } else if (motif === 'racing') {
      scene = `
        <path d="M680 1080 Q1160 520 1920 260 L1920 440 Q1300 660 1040 1080 Z" fill="url(#g2)" opacity="0.82"/>
        <path d="M840 1080 Q1240 600 1920 340" stroke="#ffffff" stroke-width="6" stroke-dasharray="32 24" fill="none" opacity="0.75"/>
        <path d="M720 1080 Q1180 540 1920 275" stroke="#f59e0b" stroke-width="5" fill="none" opacity="0.9"/>
        <path d="M1010 1080 Q1320 660 1920 425" stroke="#38bdf8" stroke-width="5" fill="none" opacity="0.9"/>
        <circle cx="1510" cy="200" r="95" fill="#f43f5e" opacity="0.36"/>`;
    } else if (motif === 'underworld') {
      scene = `
        <path d="M980 860 L1140 240 L1240 520 L1380 170 L1520 490 L1660 220 L1820 860 Z" fill="#450a0a" opacity="0.78"/>
        <circle cx="1380" cy="340" r="185" fill="#ef4444" opacity="0.28"/>
        <path d="M1260 440 L1380 220 L1500 440 L1380 390 Z" fill="${accent}" opacity="0.75"/>
        <g stroke="#fbbf24" stroke-width="3" opacity="0.55">
          <line x1="1380" y1="120" x2="1380" y2="620"/>
          <line x1="1150" y1="340" x2="1610" y2="340"/>
        </g>`;
    } else if (motif === 'prime') {
      scene = `
        <circle cx="1380" cy="330" r="240" fill="${accent}" opacity="0.18"/>
        <ellipse cx="1380" cy="330" rx="310" ry="95" fill="none" stroke="${accent}" stroke-width="4" opacity="0.45" transform="rotate(-18 1380 330)"/>
        <circle cx="1380" cy="330" r="105" fill="#0c4a6e" stroke="${accent}" stroke-width="3" opacity="0.88"/>
        <path d="M1290 310 Q1380 265 1470 310 L1445 365 Q1380 340 1315 365 Z" fill="#22d3ee" opacity="0.92"/>`;
    } else if (motif === 'wonder') {
      scene = `
        <circle cx="1410" cy="310" r="210" fill="#ec4899" opacity="0.24"/>
        <circle cx="1220" cy="390" r="130" fill="#f59e0b" opacity="0.22"/>
        <circle cx="1580" cy="240" r="95" fill="#38bdf8" opacity="0.28"/>
        <g transform="translate(1390,320)">
          <circle cx="0" cy="-68" r="34" fill="#38bdf8" opacity="0.85"/>
          <circle cx="64" cy="-22" r="34" fill="#fbbf24" opacity="0.85"/>
          <circle cx="40" cy="54" r="34" fill="#f472b6" opacity="0.85"/>
          <circle cx="-40" cy="54" r="34" fill="#a78bfa" opacity="0.85"/>
          <circle cx="-64" cy="-22" r="34" fill="#34d399" opacity="0.85"/>
          <circle cx="0" cy="0" r="38" fill="#ffffff" opacity="0.95"/>
        </g>`;
    } else {
      scene = `
        <circle cx="1380" cy="350" r="240" fill="${accent}" opacity="0.22"/>
        <circle cx="1380" cy="350" r="130" fill="${c3}" opacity="0.35"/>
        <path d="M920 740 L1380 210 L1840 740 Z" fill="#0f172a" opacity="0.75"/>
        <path d="M1080 740 L1380 340 L1680 740 Z" fill="${accent}" opacity="0.25"/>`;
    }

    const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1920 1080" preserveAspectRatio="xMidYMid slice">
      <defs>
        <linearGradient id="g1" x1="0%" y1="0%" x2="100%" y2="100%">
          <stop offset="0%" stop-color="${c1}"/>
          <stop offset="52%" stop-color="${c2}"/>
          <stop offset="100%" stop-color="${c3}"/>
        </linearGradient>
        <linearGradient id="g2" x1="0%" y1="0%" x2="100%" y2="0%">
          <stop offset="0%" stop-color="${accent}"/>
          <stop offset="100%" stop-color="${c3}"/>
        </linearGradient>
        <radialGradient id="rad" cx="72%" cy="32%" r="55%">
          <stop offset="0%" stop-color="${accent}" stop-opacity="0.45"/>
          <stop offset="100%" stop-color="#05070c" stop-opacity="0"/>
        </radialGradient>
      </defs>
      <rect width="1920" height="1080" fill="url(#g1)"/>
      <rect width="1920" height="1080" fill="url(#rad)"/>
      ${scene}
      <g opacity="0.35" fill="#ffffff">
        <circle cx="980" cy="140" r="2.5"/><circle cx="1140" cy="95" r="2"/><circle cx="1690" cy="150" r="3"/>
        <circle cx="1770" cy="310" r="2"/><circle cx="1220" cy="490" r="2.5"/><circle cx="1580" cy="590" r="2"/>
      </g>
    </svg>`;
    return `data:image/svg+xml;charset=utf-8,${encodeURIComponent(svg)}`;
  }

  function makeSquareIconSvg(cfg) {
    const { c1, c2, accent, glyph, shortTitle } = cfg.art;
    const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
      <defs>
        <linearGradient id="bg" x1="0%" y1="0%" x2="100%" y2="100%">
          <stop offset="0%" stop-color="${c2}"/>
          <stop offset="100%" stop-color="${c1}"/>
        </linearGradient>
      </defs>
      <rect width="256" height="256" fill="url(#bg)"/>
      <circle cx="196" cy="58" r="68" fill="${accent}" opacity="0.18"/>
      <text x="128" y="124" text-anchor="middle" font-size="68" fill="#ffffff" font-family="Segoe UI, sans-serif" font-weight="900">${glyph}</text>
      <rect x="0" y="178" width="256" height="78" fill="rgba(5,7,12,0.74)"/>
      <rect x="18" y="178" width="44" height="4" rx="2" fill="${accent}"/>
      <text x="18" y="214" font-size="20" fill="#ffffff" font-family="Segoe UI, sans-serif" font-weight="900">${shortTitle}</text>
      <text x="18" y="236" font-size="12" fill="${accent}" font-family="Segoe UI, sans-serif" font-weight="800">${cfg.genre}</text>
    </svg>`;
    return `data:image/svg+xml;charset=utf-8,${encodeURIComponent(svg)}`;
  }

  function makeHomebrewBannerSvg(hb) {
    const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 320 180">
      <defs>
        <linearGradient id="hbBg" x1="0%" y1="0%" x2="100%" y2="100%">
          <stop offset="0%" stop-color="${hb.color}"/>
          <stop offset="100%" stop-color="#070a12"/>
        </linearGradient>
      </defs>
      <rect width="320" height="180" fill="url(#hbBg)"/>
      <circle cx="268" cy="40" r="70" fill="#ffffff" opacity="0.08"/>
      <rect x="20" y="22" width="54" height="54" rx="14" fill="rgba(5,7,12,0.5)" stroke="rgba(255,255,255,0.24)" stroke-width="1.5"/>
      <text x="47" y="59" text-anchor="middle" font-size="28" fill="#ffffff">${hb.icon}</text>
      <text x="20" y="124" font-size="24" font-weight="900" fill="#ffffff" font-family="Segoe UI, sans-serif">${hb.name}</text>
      <text x="20" y="148" font-size="13" font-weight="700" fill="rgba(255,255,255,0.78)" font-family="Segoe UI, sans-serif">${hb.tag}</text>
    </svg>`;
    return `data:image/svg+xml;charset=utf-8,${encodeURIComponent(svg)}`;
  }

  const GAMES = [
    {
      id: 'zelda-totk',
      title: 'The Legend of Zelda: Tears of the Kingdom',
      short: 'Zelda: Tears of the Kingdom',
      badge: '★ CONTINUE PLAYING',
      badgeClass: 'badge-continue',
      genre: 'Action Adventure',
      year: '2023',
      size: '16.4 GB',
      playtime: '84 hrs played',
      lastPlayed: 'Played today',
      favorite: true,
      overview: 'Soar across floating sky islands, explore the mysterious Depths, and build incredible machines to save the kingdom of Hyrule.',
      art: { c1: '#06191f', c2: '#0f3d3e', c3: '#07131c', accent: '#2dd4bf', motif: 'skyislands', glyph: '▲', shortTitle: 'Zelda: TotK' }
    },
    {
      id: 'metroid-dread',
      title: 'Metroid Dread',
      short: 'Metroid Dread',
      badge: '★ IN YOUR LIBRARY',
      badgeClass: 'badge-library',
      genre: 'Action Sci-Fi',
      year: '2021',
      size: '4.3 GB',
      playtime: '19 hrs played',
      lastPlayed: 'Yesterday',
      favorite: true,
      overview: 'Join bounty hunter Samus Aran on the remote planet ZDR as she uncovers a terrifying mechanical threat deep beneath the surface.',
      art: { c1: '#090d1b', c2: '#1e1b4b', c3: '#31102f', accent: '#38bdf8', motif: 'cyberlab', glyph: '◈', shortTitle: 'Metroid Dread' }
    },
    {
      id: 'mario-odyssey',
      title: 'Super Mario Odyssey',
      short: 'Super Mario Odyssey',
      badge: '★ FAVORITE',
      badgeClass: 'badge-seerr',
      genre: '3D Platformer',
      year: '2017',
      size: '5.7 GB',
      playtime: '42 hrs played',
      lastPlayed: '2 days ago',
      favorite: true,
      overview: 'Travel across dazzling kingdoms aboard the Odyssey airship with your new partner Cappy to rescue Princess Peach from Bowser.',
      art: { c1: '#1a0a16', c2: '#7f1d1d', c3: '#1e1b4b', accent: '#fbbf24', motif: 'odyssey', glyph: '★', shortTitle: 'Mario Odyssey' }
    },
    {
      id: 'hollow-knight',
      title: 'Hollow Knight',
      short: 'Hollow Knight',
      badge: '★ IN YOUR LIBRARY',
      badgeClass: 'badge-library',
      genre: 'Adventure',
      year: '2018',
      size: '5.3 GB',
      playtime: '56 hrs played',
      lastPlayed: '3 days ago',
      favorite: false,
      overview: 'Descend into the forgotten underground kingdom of Hallownest, battling tainted creatures and uncovering ancient secrets.',
      art: { c1: '#050814', c2: '#172554', c3: '#0f172a', accent: '#93c5fd', motif: 'hollow', glyph: '❖', shortTitle: 'Hollow Knight' }
    },
    {
      id: 'mario-kart-8',
      title: 'Mario Kart 8 Deluxe',
      short: 'Mario Kart 8 Deluxe',
      badge: '★ PARTY FAVORITE',
      badgeClass: 'badge-seerr',
      genre: 'Racing',
      year: '2017',
      size: '11.4 GB',
      playtime: '112 hrs played',
      lastPlayed: '4 days ago',
      favorite: true,
      overview: 'Race across 96 iconic tracks with friends on the couch or solo in the biggest Mario Kart collection ever assembled.',
      art: { c1: '#0a1226', c2: '#1d4ed8', c3: '#7c2d12', accent: '#f59e0b', motif: 'racing', glyph: '⚑', shortTitle: 'Mario Kart 8' }
    },
    {
      id: 'hades',
      title: 'Hades',
      short: 'Hades',
      badge: '★ IN YOUR LIBRARY',
      badgeClass: 'badge-continue',
      genre: 'Action Roguelike',
      year: '2020',
      size: '5.8 GB',
      playtime: '71 hrs played',
      lastPlayed: 'Last week',
      favorite: false,
      overview: 'Defy the god of the dead as you hack and slash your way out of the Underworld with the help of the Olympian gods.',
      art: { c1: '#16060a', c2: '#7f1d1d', c3: '#2e1065', accent: '#fb923c', motif: 'underworld', glyph: '⚡', shortTitle: 'Hades' }
    },
    {
      id: 'xenoblade-3',
      title: 'Xenoblade Chronicles 3',
      short: 'Xenoblade Chronicles 3',
      badge: '★ IN YOUR LIBRARY',
      badgeClass: 'badge-library',
      genre: 'RPG',
      year: '2022',
      size: '19.8 GB',
      playtime: '95 hrs played',
      lastPlayed: 'Last week',
      favorite: false,
      overview: 'Join Noah, Mio, and their companions on an unforgettable journey across the vast war-torn world of Aionios.',
      art: { c1: '#0d091f', c2: '#4c1d95', c3: '#1e293b', accent: '#c084fc', motif: 'default', glyph: '✦', shortTitle: 'Xenoblade 3' }
    },
    {
      id: 'smash-ultimate',
      title: 'Super Smash Bros. Ultimate',
      short: 'Smash Bros. Ultimate',
      badge: '★ FAVORITE',
      badgeClass: 'badge-seerr',
      genre: 'Fighting',
      year: '2018',
      size: '17.3 GB',
      playtime: '138 hrs played',
      lastPlayed: '2 weeks ago',
      favorite: true,
      overview: 'Gaming icons clash in the ultimate showdown featuring every fighter in series history and over a hundred stages.',
      art: { c1: '#140c08', c2: '#9a3412', c3: '#0f172a', accent: '#f97316', motif: 'default', glyph: '✚', shortTitle: 'Smash Ultimate' }
    }
  ];

  // Clean, authentic game metadata for titles available on your Local Network / PC / NAS
  const NETWORK_CATALOG = [
    {
      id: 'metroid-prime',
      title: 'Metroid Prime Remastered',
      short: 'Metroid Prime Remastered',
      badge: '★ IN YOUR LIBRARY',
      badgeClass: 'badge-continue',
      genre: 'Sci-Fi Adventure',
      year: '2023',
      size: '6.8 GB',
      playtime: 'Ready to play',
      lastPlayed: 'Recently added',
      favorite: false,
      filename: 'Metroid Prime Remastered.nsz',
      overview: 'Step behind the visor of Samus Aran and explore the atmospheric, alien world of Tallon IV in a stunning remaster of the classic adventure.',
      art: { c1: '#051524', c2: '#0c4a6e', c3: '#3b0764', accent: '#38bdf8', motif: 'prime', glyph: '◉', shortTitle: 'Metroid Prime' }
    },
    {
      id: 'mario-wonder',
      title: 'Super Mario Bros. Wonder',
      short: 'Super Mario Bros. Wonder',
      badge: '★ IN YOUR LIBRARY',
      badgeClass: 'badge-seerr',
      genre: 'Platformer',
      year: '2023',
      size: '3.6 GB',
      playtime: 'Ready to play',
      lastPlayed: 'Recently added',
      favorite: false,
      filename: 'Super Mario Bros Wonder.nsz',
      overview: 'Expect the unexpected in the Flower Kingdom as Wonder Flowers bend the rules of every course with surreal surprises and couch co-op fun.',
      art: { c1: '#1a0b2e', c2: '#be185d', c3: '#1e3a8a', accent: '#fbbf24', motif: 'wonder', glyph: '✿', shortTitle: 'Mario Wonder' }
    },
    {
      id: 'luigi-mansion-3',
      title: "Luigi's Mansion 3",
      short: "Luigi's Mansion 3",
      badge: '★ IN YOUR LIBRARY',
      badgeClass: 'badge-library',
      genre: 'Action Adventure',
      year: '2019',
      size: '6.4 GB',
      playtime: 'Ready to play',
      lastPlayed: 'Recently added',
      favorite: false,
      filename: 'Luigis Mansion 3.nsp',
      overview: 'A dream hotel vacation turns spooky when Luigi must rescue Mario and friends floor by floor using the Poltergust G-00 and Gooigi.',
      art: { c1: '#071b14', c2: '#14532d', c3: '#312e81', accent: '#4ade80', motif: 'hollow', glyph: '👻', shortTitle: "Luigi's Mansion 3" }
    },
    {
      id: 'pikmin-4',
      title: 'Pikmin 4',
      short: 'Pikmin 4',
      badge: '★ IN YOUR LIBRARY',
      badgeClass: 'badge-continue',
      genre: 'Strategy Adventure',
      year: '2023',
      size: '10.6 GB',
      playtime: 'Ready to play',
      lastPlayed: 'Recently added',
      favorite: false,
      filename: 'Pikmin 4.nsz',
      overview: 'Lead a squad of adorable plant-like Pikmin and your rescue pup Oatchi across a lush, oversized world to find stranded explorers.',
      art: { c1: '#071a12', c2: '#15803d', c3: '#0c4a6e', accent: '#fde047', motif: 'skyislands', glyph: '🌱', shortTitle: 'Pikmin 4' }
    }
  ];

  // Clean, user-friendly Homebrew apps (NO Russian DBI app!)
  const HOMEBREW = [
    { id: 'hb-retroarch', name: 'RetroArch', tag: 'Classic Consoles', color: '#334155', icon: '🕹', category: 'Emulation', desc: 'Play your favorite classic games from SNES, Nintendo 64, Game Boy Advance, PlayStation, and more in one place.' },
    { id: 'hb-moonlight', name: 'Moonlight', tag: 'PC Game Streaming', color: '#4f46e5', icon: '🖥', category: 'Streaming', desc: 'Stream games directly from your home gaming PC to your Switch with crisp visuals and responsive controls.' },
    { id: 'hb-jksv', name: 'Save Backup', tag: 'JKSV Manager', color: '#0f766e', icon: '💾', category: 'Utilities', desc: 'Safely back up and restore your game progress to your microSD card or home network anytime.' },
    { id: 'hb-hekate', name: 'Hekate Tools', tag: 'Boot & System', color: '#b45309', icon: '⚡', category: 'System', desc: 'Quickly restart into Hekate, switch between modes, or manage your Switch startup options.' },
    { id: 'hb-updater', name: 'System Updater', tag: 'Wi-Fi Updates', color: '#7e22ce', icon: '↻', category: 'System', desc: 'Keep your custom firmware, themes, and system components up to date over Wi-Fi.' },
    { id: 'hb-media', name: 'Media Player', tag: 'Movies & Music', color: '#0369a1', icon: '🎬', category: 'Media', desc: 'Watch videos and listen to music stored on your microSD card or shared from your home network.' },
    { id: 'hb-files', name: 'File Explorer', tag: 'Browse Storage', color: '#475569', icon: '📁', category: 'Utilities', desc: 'Browse, copy, and organize folders on your microSD card with a clean controller-friendly interface.' },
    { id: 'hb-wireless', name: 'Wireless Drive', tag: 'Network Share', color: '#1d4ed8', icon: '📡', category: 'Network', desc: 'Access your microSD card wirelessly from your computer to manage saves, screenshots, and homebrew.' }
  ];

  [...GAMES, ...NETWORK_CATALOG].forEach(g => {
    g.backdrop = makeBackdropSvg(g);
    g.icon = makeSquareIconSvg(g);
  });
  HOMEBREW.forEach(h => {
    h.banner = makeHomebrewBannerSvg(h);
    h.backdrop = makeBackdropSvg({
      art: { c1: '#05070c', c2: h.color, c3: '#090e1a', accent: '#f59e0b', motif: 'default' }
    });
  });

  // Built-In Native Monolith Network + USB Background Installer Engine
  class MonolithInstallerEngine {
    constructor() {
      this.serverEnabled = true;
      this.webUrl = 'http://192.168.0.142:8080';
      this.lanShareUrl = 'http://192.168.0.100/switch-games/';
      this.usbReady = true;
      this.sdFreeGB = 148.6;
      this.sdTotalGB = 512.0;
      this.nandFreeGB = 14.2;
      this.nandTotalGB = 32.0;
      this.paused = false;
      this.listeners = [];
      this.jobs = [
        {
          uid: 'lan-1',
          title: 'Metroid Prime Remastered',
          sizeGB: 6.8,
          progress: 58,
          speedMBs: 29.4,
          source: 'Wi-Fi Upload',
          stage: 'Installing over network...',
          status: 'active',
          gameRef: NETWORK_CATALOG[0]
        }
      ];
      this._timer = setInterval(() => this._tick(), 950);
    }

    subscribe(fn) {
      this.listeners.push(fn);
      return () => { this.listeners = this.listeners.filter(l => l !== fn); };
    }

    emit(evt) {
      this.listeners.forEach(fn => { try { fn(this, evt); } catch (e) {} });
    }

    toggleServer() {
      this.serverEnabled = !this.serverEnabled;
      this.emit({
        type: 'status',
        msg: this.serverEnabled ? `Network Installer ready at ${this.webUrl}` : 'Background Installer paused'
      });
    }

    installFromNetwork(gameId, sourceLabel = 'Local Network') {
      const candidate = NETWORK_CATALOG.find(g => g.id === gameId) || NETWORK_CATALOG[0];
      if (this.jobs.some(j => j.gameRef && j.gameRef.id === candidate.id && j.status !== 'done')) {
        this.emit({ type: 'status', msg: `${candidate.short} is already installing` });
        return;
      }
      const job = {
        uid: 'job-' + Date.now(),
        title: candidate.title,
        sizeGB: parseFloat(candidate.size),
        progress: 2,
        speedMBs: 31.2,
        source: sourceLabel,
        stage: `Receiving via ${sourceLabel}...`,
        status: this.getActiveJob() ? 'queued' : 'active',
        gameRef: candidate
      };
      this.jobs.unshift(job);
      this.emit({ type: 'queued', job, msg: `Started installing ${candidate.short} over ${sourceLabel}` });
    }

    installCustomFile(fileName, sizeBytes) {
      const cleanName = fileName.replace(/\.(nsp|nsz|xci|xcz)$/i, '').replace(/[_-]+/g, ' ').trim() || 'Uploaded Game';
      const sizeGB = sizeBytes ? Math.max(0.2, +(sizeBytes / (1024 * 1024 * 1024)).toFixed(2)) : 4.2;
      const customGame = {
        id: 'custom-' + Date.now(),
        title: cleanName,
        short: cleanName,
        badge: '★ IN YOUR LIBRARY',
        badgeClass: 'badge-continue',
        genre: 'Switch Game',
        year: '2026',
        size: `${sizeGB} GB`,
        playtime: 'Ready to play',
        lastPlayed: 'Just added',
        favorite: false,
        overview: `Ready to launch from your Switch library.`,
        art: { c1: '#071422', c2: '#1e3a8a', c3: '#3b0764', accent: '#f59e0b', motif: 'skyislands', glyph: '★', shortTitle: cleanName.slice(0, 14) }
      };
      customGame.backdrop = makeBackdropSvg(customGame);
      customGame.icon = makeSquareIconSvg(customGame);

      const job = {
        uid: 'job-' + Date.now(),
        title: cleanName,
        sizeGB,
        progress: 4,
        speedMBs: 33.6,
        source: 'Web Browser Drop',
        stage: 'Uploading over Wi-Fi...',
        status: this.getActiveJob() ? 'queued' : 'active',
        gameRef: customGame
      };
      this.jobs.unshift(job);
      this.emit({ type: 'queued', job, msg: `Uploading ${cleanName} from browser...` });
    }

    getActiveJob() {
      return this.jobs.find(j => j.status === 'active') || null;
    }

    _tick() {
      if (!this.serverEnabled || this.paused) return;
      let active = this.getActiveJob();
      if (!active) {
        const nextQueued = this.jobs.find(j => j.status === 'queued');
        if (nextQueued) {
          nextQueued.status = 'active';
          active = nextQueued;
        } else {
          return;
        }
      }
      active.progress = Math.min(100, active.progress + (3.2 + Math.random() * 4.2));
      active.speedMBs = +(25 + Math.random() * 10).toFixed(1);
      if (active.progress < 78) active.stage = `Transferring over ${active.source}...`;
      else if (active.progress < 100) active.stage = 'Finalizing installation...';
      else {
        active.progress = 100;
        active.speedMBs = 0;
        active.status = 'done';
        active.stage = 'Ready to play';
        this.sdFreeGB = Math.max(2, +(this.sdFreeGB - active.sizeGB).toFixed(1));
        if (active.gameRef && !GAMES.find(g => g.id === active.gameRef.id)) {
          GAMES.unshift(active.gameRef);
        }
        this.emit({ type: 'installed', job: active, msg: `${active.title} is ready to play!` });
        return;
      }
      this.emit({ type: 'tick', job: active });
    }
  }

  const installer = new MonolithInstallerEngine();

  function getClockString() {
    return new Date().toLocaleTimeString([], { hour: 'numeric', minute: '2-digit' });
  }

  function showToast(msg, accent = '#f59e0b') {
    let el = document.getElementById('nxToast');
    if (!el) {
      el = document.createElement('div');
      el.id = 'nxToast';
      Object.assign(el.style, {
        position: 'fixed', bottom: '28px', right: '36px', zIndex: '9999',
        background: 'rgba(12, 16, 26, 0.96)', color: '#ffffff',
        border: '1px solid rgba(255,255,255,0.18)', borderRadius: '14px',
        padding: '13px 22px', fontSize: '15px', fontWeight: '800',
        boxShadow: '0 16px 40px rgba(0,0,0,0.75)', display: 'flex',
        alignItems: 'center', gap: '10px', transition: 'opacity 0.22s ease, transform 0.22s ease',
        opacity: '0', transform: 'translateY(10px)', pointerEvents: 'none'
      });
      document.body.appendChild(el);
    }
    el.innerHTML = `<span style="width:10px;height:10px;border-radius:50%;background:${accent};box-shadow:0 0 10px ${accent};display:inline-block;"></span><span>${msg}</span>`;
    el.style.opacity = '1';
    el.style.transform = 'translateY(0)';
    clearTimeout(el._t);
    el._t = setTimeout(() => {
      el.style.opacity = '0';
      el.style.transform = 'translateY(10px)';
    }, 2800);
  }

  return { GAMES, NETWORK_CATALOG, HOMEBREW, installer, getClockString, showToast };
})();
