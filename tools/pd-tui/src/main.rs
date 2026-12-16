//! fojo-tui: the terminal dashboards.
//!
//! One binary, a deck per role (`--deck gameplay|dev|admin`). It talks to
//! pd over the intercom (`api.json`, see sockcore) when given one, and runs
//! dry — every line logged, nothing sent — when not, so the map and the
//! can be worked on with no game behind it.
//!
//! STATUS: two tabs. The squad (cards for your side, from pd's `squad`) and
//! the map (the height map, its strip and the line log, from `state`).
//! Stage geometry still comes from a dump, tools/stage-from-assets.py.

mod app;
mod height;
mod map;
mod poll;
mod roster;
mod squad;
mod stage;

use std::io::Write as _;
use std::path::PathBuf;
use std::time::Duration;

use anyhow::Context as _;
use clap::{Parser, Subcommand};
use crossterm::event::{self, DisableMouseCapture, EnableMouseCapture};
use crossterm::terminal::{
    disable_raw_mode, enable_raw_mode, EnterAlternateScreen, LeaveAlternateScreen,
};
use ratatui::backend::CrosstermBackend;
use ratatui::Terminal;

use app::{App, Deck, DryRun, Sink, Tab};
use stage::Stage;

#[derive(Parser)]
#[command(name = "fojo-tui", about = "terminal dashboards for Friends of Joanna")]
struct Cli {
    /// Which deck to show.
    #[arg(long, value_enum, default_value = "dev")]
    deck: Deck,
    /// A stage dump (tools/stage-from-assets.py). Without it, a made-up stage.
    #[arg(long)]
    stage: Option<PathBuf>,
    /// pd's api.json; without it the TUI runs dry.
    #[arg(long)]
    api: Option<PathBuf>,
    /// The tab to open on (default: squad for the gameplay deck, else map).
    #[arg(long, value_enum)]
    tab: Option<Tab>,
    /// Card colours and labels; default ~/.config/fojo-tui/roster.ini.
    #[arg(long)]
    roster: Option<PathBuf>,
    #[command(subcommand)]
    cmd: Option<Cmd>,
}

#[derive(Subcommand)]
enum Cmd {
    /// Render one frame to stdout and exit (plain text, or HTML with --html).
    Snapshot {
        #[arg(long, default_value = "120x36")]
        size: String,
        #[arg(long)]
        html: bool,
        /// Centre the height zone on this y.
        #[arg(long, allow_hyphen_values = true)]
        focus: Option<f32>,
        /// Half-height of the zone.
        #[arg(long)]
        band: Option<f32>,
        /// Hide what is outside the zone.
        #[arg(long)]
        no_ghosts: bool,
        /// Left-click these cells in order, "col,row" (repeatable).
        #[arg(long)]
        click: Vec<String>,
        /// Pretend the mouse is over this cell, "col,row".
        #[arg(long)]
        hover: Option<String>,
        /// Select this chrnum first.
        #[arg(long)]
        select: Option<u16>,
        /// Then right-click this cell, "col,row".
        #[arg(long)]
        rclick: Option<String>,
    },
}

/// The intercom as a sink: one request, one reply, blocking on a small
/// runtime. Enough for a dashboard that sends a line when a human clicks.
struct IntercomSink {
    rt: tokio::runtime::Runtime,
    ic: sockcore::intercom::Intercom,
}

impl Sink for IntercomSink {
    fn send(&mut self, line: &str) -> Result<String, String> {
        self.rt
            .block_on(self.ic.exec(line, None))
            .map(|r| r.text)
            .map_err(|e| e.to_string())
    }
}

fn load(cli: &Cli) -> anyhow::Result<Stage> {
    let stage = match &cli.stage {
        Some(p) => Stage::load(p)
            .with_context(|| format!("loading {}", p.display()))?
            .with_fake_chrs(),
        None => stage::fake_stage(),
    };
    Ok(stage)
}

fn main() -> anyhow::Result<()> {
    let cli = Cli::parse();
    let stage = load(&cli)?;
    let live = cli.api.is_some();
    let sink: Box<dyn Sink> = match &cli.api {
        Some(p) => {
            let info = sockcore::intercom::ApiInfo::load(p)?;
            let rt = tokio::runtime::Builder::new_current_thread()
                .enable_all()
                .build()?;
            let ic = rt.block_on(sockcore::intercom::Intercom::connect(&info))?;
            Box::new(IntercomSink { rt, ic })
        }
        None => Box::new(DryRun),
    };
    let roster = roster::Roster::load(cli.roster.as_deref())?;
    let mut app = App::with_roster(cli.deck, stage, sink, roster);
    if let Some(t) = cli.tab {
        app.tab = t;
    }
    if live {
        // pd's chrs and squad, not the made-up ones
        app.go_live();
        app.poll_state();
        if let Some(me) = app.stage.chrs.iter().find(|c| c.side == stage::Side::Me) {
            app.view.focus_y = me.pos.y;
        }
        if app.tab == Tab::Squad {
            app.poll_squad();
        }
    }

    if let Some(Cmd::Snapshot {
        size,
        html,
        focus,
        band,
        no_ghosts,
        click,
        hover,
        select,
        rclick,
    }) = cli.cmd
    {
        let (w, h) = size
            .split_once('x')
            .and_then(|(a, b)| Some((a.parse().ok()?, b.parse().ok()?)))
            .context("--size WxH")?;
        if let Some(y) = focus {
            app.view.focus_y = y;
        }
        if let Some(b) = band {
            app.view.band = b;
        }
        if no_ghosts {
            app.view.ghosts = false;
        }
        if let Some(n) = select {
            app.view.selected = Some(map::Hit::Chr(n));
        }
        // lay out once so map_area is known, then apply the hover and draw again
        let _ = app::render_to_buffer(&mut app, w, h);
        let mut mouse = |spec: Option<String>, kind: event::MouseEventKind| -> anyhow::Result<()> {
            if let Some((c, r)) = spec.as_deref().and_then(|s| s.split_once(',')) {
                let (c, r): (u16, u16) = (c.parse()?, r.parse()?);
                app.handle(event::Event::Mouse(event::MouseEvent {
                    kind,
                    column: c,
                    row: r,
                    modifiers: event::KeyModifiers::NONE,
                }));
            }
            Ok(())
        };
        for c in click {
            mouse(
                Some(c),
                event::MouseEventKind::Down(event::MouseButton::Left),
            )?;
        }
        mouse(
            rclick,
            event::MouseEventKind::Down(event::MouseButton::Right),
        )?;
        mouse(hover, event::MouseEventKind::Moved)?;
        let buf = app::render_to_buffer(&mut app, w, h);
        let out = if html {
            snapshot::html(&buf)
        } else {
            snapshot::text(&buf)
        };
        std::io::stdout().write_all(out.as_bytes())?;
        return Ok(());
    }

    enable_raw_mode()?;
    let mut stdout = std::io::stdout();
    crossterm::execute!(stdout, EnterAlternateScreen, EnableMouseCapture)?;
    let mut term = Terminal::new(CrosstermBackend::new(stdout))?;
    let result = run(&mut term, &mut app);
    disable_raw_mode()?;
    crossterm::execute!(
        term.backend_mut(),
        LeaveAlternateScreen,
        DisableMouseCapture
    )?;
    term.show_cursor()?;
    result
}

fn run(
    term: &mut Terminal<CrosstermBackend<std::io::Stdout>>,
    app: &mut App,
) -> anyhow::Result<()> {
    loop {
        if app.poll_due() {
            app.poll();
        }
        term.draw(|f| app.draw(f))?;
        if event::poll(Duration::from_millis(50))? {
            app.handle(event::read()?);
        }
        if app.quit {
            return Ok(());
        }
    }
}

mod snapshot {
    use ratatui::buffer::Buffer;
    use ratatui::style::{Color, Modifier};

    pub fn text(buf: &Buffer) -> String {
        let mut s = String::new();
        for y in 0..buf.area.height {
            let mut line = String::new();
            for x in 0..buf.area.width {
                line.push_str(buf[(x, y)].symbol());
            }
            s.push_str(line.trim_end());
            s.push('\n');
        }
        s
    }

    fn css(c: Color, default: &str) -> String {
        match c {
            Color::Reset => default.into(),
            Color::Black => "#1a1a1a".into(),
            Color::Red => "#e06c75".into(),
            Color::Green => "#98c379".into(),
            Color::Yellow => "#e5c07b".into(),
            Color::Blue => "#61afef".into(),
            Color::Magenta => "#c678dd".into(),
            Color::Cyan => "#56b6c2".into(),
            Color::Gray => "#abb2bf".into(),
            Color::DarkGray => "#6b717d".into(),
            Color::White => "#ffffff".into(),
            Color::Rgb(r, g, b) => format!("#{r:02x}{g:02x}{b:02x}"),
            _ => default.into(),
        }
    }

    /// The buffer as a `<pre>` with one span per run of identical style.
    pub fn html(buf: &Buffer) -> String {
        let mut s = String::from("<pre class=\"tui\">");
        for y in 0..buf.area.height {
            let mut last: Option<String> = None;
            for x in 0..buf.area.width {
                let c = &buf[(x, y)];
                let mut fg = css(c.fg, "#d7dae0");
                let mut bg = css(c.bg, "transparent");
                if c.modifier.contains(Modifier::REVERSED) {
                    std::mem::swap(&mut fg, &mut bg);
                    if bg == "transparent" {
                        bg = "#d7dae0".into();
                    }
                    if fg == "transparent" {
                        fg = "#1a1a1a".into();
                    }
                }
                let mut style = format!("color:{fg};background:{bg}");
                if c.modifier.contains(Modifier::BOLD) {
                    style.push_str(";font-weight:bold");
                }
                if c.modifier.contains(Modifier::UNDERLINED) {
                    style.push_str(";text-decoration:underline");
                }
                if last.as_deref() != Some(&style) {
                    if last.is_some() {
                        s.push_str("</span>");
                    }
                    s.push_str(&format!("<span style=\"{style}\">"));
                    last = Some(style);
                }
                let sym = c.symbol();
                match sym {
                    "<" => s.push_str("&lt;"),
                    ">" => s.push_str("&gt;"),
                    "&" => s.push_str("&amp;"),
                    _ => s.push_str(sym),
                }
            }
            if last.is_some() {
                s.push_str("</span>");
            }
            s.push('\n');
        }
        s.push_str("</pre>");
        s
    }
}
