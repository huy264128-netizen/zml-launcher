//! One launcher-owned service and OS child per session. No pipe IO in this ABI.
use anyhow::{Context, Result, ensure};
use modrinth_sandbox::{
    SandboxChild, SandboxCommand, SandboxEnv, SandboxStdio,
    api::{SandboxApiChild, SandboxApiLauncher, SandboxApiService},
    default_path_rules::{hard_path_rules, soft_path_rules},
    minecraft::MINECRAFT_PASSTHROUGH_ENVIRONMENT,
};
use serde_json::{Value, json};
use std::{
    ffi::{CStr, CString, c_char},
    path::PathBuf,
    sync::Arc,
};
use tokio::{runtime::Runtime, sync::oneshot::Sender};
use uuid::Uuid;

type Reply = Sender<Arc<str>>;
type Login = extern "C" fn(usize, *const u8, *mut Reply);
struct Account(Uuid, usize, Login);
impl SandboxApiLauncher for Account {
    fn login(&self, uuid: Uuid, reply: Reply) {
        if self.0 == uuid {
            (self.2)(
                self.1,
                uuid.as_bytes().as_ptr(),
                Box::into_raw(Box::new(reply)),
            );
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn zml_sb_reply(reply: *mut Reply, token: *const c_char) {
    let reply = unsafe { Box::from_raw(reply) };
    if !token.is_null() {
        if let Ok(t) = unsafe { CStr::from_ptr(token) }.to_str() {
            let _ = reply.send(t.into());
        }
    }
}

pub struct Session {
    child: Option<SandboxChild>,
    api: SandboxApiChild,
    env: SandboxEnv,
    rt: Runtime,
}

fn report(error: &mut *mut c_char, result: Result<()>) -> bool {
    match result {
        Ok(()) => true,
        Err(e) => {
            *error = CString::new(format!("{e:#}").replace('\0', ""))
                .unwrap()
                .into_raw();
            false
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn zml_sb_free(s: *mut c_char) {
    if !s.is_null() {
        drop(unsafe { CString::from_raw(s) });
    }
}
#[unsafe(no_mangle)]
pub extern "C" fn zml_sb_helper() -> i32 {
    modrinth_sandbox::helper::run_default()
        .map(i32::from)
        .unwrap_or(-1)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn zml_sb_open(
    uuid: &[u8; 16],
    ctx: usize,
    login: Login,
    agent: *const c_char,
    out: &mut *mut Session,
    options: &mut *mut c_char,
    error: &mut *mut c_char,
) -> bool {
    report(
        error,
        (|| {
            let agent = unsafe { CStr::from_ptr(agent) }.to_str()?;
            ensure!(
                std::fs::read(agent).context("SandboxAgent.jar")?
                    == include_bytes!(env!("ZML_AGENT_JAR")),
                "SandboxAgent.jar mismatch"
            );
            let uuid = Uuid::from_bytes(*uuid);
            ensure!(!uuid.is_nil(), "Invalid Minecraft account");
            let rt = tokio::runtime::Builder::new_multi_thread()
                .worker_threads(2)
                .enable_all()
                .build()?;
            let (env, api) = rt.block_on(async {
                let env = SandboxEnv::new().await?;
                let client = reqwest::Client::builder()
                    .redirect(reqwest::redirect::Policy::none())
                    .connect_timeout(std::time::Duration::from_secs(10))
                    .read_timeout(std::time::Duration::from_secs(30))
                    .build()?;
                let service = SandboxApiService::new_with_client(
                    0,
                    Arc::new(Account(uuid, ctx, login)),
                    client,
                );
                Ok::<_, anyhow::Error>((env, service.start_local(uuid).await?))
            })?;
            let mut args = api.get_jvm_arguments();
            args.retain(|s| {
                !s.starts_with("-Dmodrinth.sandboxagent.transform.") || s.ends_with(".auth=true")
            });
            *options = CString::new(
                json!({"args":args,"token":api.get_dummy_access_token().as_ref()}).to_string(),
            )?
            .into_raw();
            *out = Box::into_raw(Box::new(Session {
                child: None,
                api,
                env,
                rt,
            }));
            Ok(())
        })(),
    )
}

#[cfg(unix)]
fn transfer(pipe: impl std::os::fd::IntoRawFd) -> isize {
    pipe.into_raw_fd() as isize
}
#[cfg(windows)]
fn transfer(pipe: impl std::os::windows::io::IntoRawHandle) -> isize {
    pipe.into_raw_handle() as isize
}

fn paths(v: &Value) -> Result<Vec<PathBuf>> {
    v.as_array()
        .context("Missing paths")?
        .iter()
        .map(|s| {
            let path = PathBuf::from(s.as_str().context("Missing path")?);
            ensure!(
                path.is_absolute() && path.exists(),
                "Missing sandbox path: {}",
                path.display()
            );
            Ok(path)
        })
        .collect()
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn zml_sb_spawn(
    s: &mut Session,
    spec: *const c_char,
    pipes: &mut [isize; 3],
    pid: &mut u32,
    error: &mut *mut c_char,
) -> bool {
    report(
        error,
        (|| {
            ensure!(s.child.is_none(), "Already running");
            let spec: Value = serde_json::from_slice(unsafe { CStr::from_ptr(spec) }.to_bytes())?;
            let mut rules = soft_path_rules();
            rules.extend(hard_path_rules());
            let cwd = PathBuf::from(spec["cwd"].as_str().context("Missing game directory")?);
            let protected_paths = paths(&spec["protect"])?;
            ensure!(
                protected_paths
                    .iter()
                    .all(|p| p.starts_with(&cwd) && p.canonicalize().ok().as_ref() == Some(p)),
                "Invalid protected path"
            );
            #[cfg(target_os = "linux")]
            ensure!(
                !std::path::Path::new("/.flatpak-info").exists(),
                "Nested read-only mounts require Bubblewrap outside Flatpak"
            );
            #[cfg(windows)]
            ensure!(
                protected_paths.is_empty(),
                "Nested read-only mounts unavailable on AppContainer"
            );
            let mut cmd = SandboxCommand::default();
            cmd.executable = spec["program"].as_str().context("Missing program")?.into();
            cmd.working_directory = Some(cwd.clone());
            cmd.read_write_paths = vec![cwd];
            cmd.read_only_paths = paths(&spec["ro"])?;
            // Some Arch JDK packages link runtime configuration into /etc.
            // Never expose the adjacent management credentials.
            #[cfg(target_os = "linux")]
            for jdk in ["java-8-openjdk", "zulu-17"] {
                if !cmd
                    .read_only_paths
                    .contains(&PathBuf::from("/usr/lib/jvm").join(jdk))
                {
                    continue;
                }
                for name in [
                    "amd64/jvm.cfg",
                    "security/java.security",
                    "security/java.policy",
                    "calendars.properties",
                    "content-types.properties",
                    "flavormap.properties",
                    "logging.properties",
                    "net.properties",
                    "sound.properties",
                    "images/cursors/cursors.properties",
                    "psfont.properties.ja",
                    "psfontj2d.properties",
                ] {
                    let path = PathBuf::from("/etc").join(jdk).join(name);
                    if path.is_file() && path.canonicalize()? == path {
                        cmd.read_only_paths.push(path);
                    }
                }
            }
            cmd.protected_paths = protected_paths;
            cmd.path_rules = rules;
            cmd.allow_network = true;
            cmd.die_with_parent = true;
            cmd.is_jvm = true;
            cmd.sandbox_name = "ZMLMinecraftSandbox".into();
            cmd.sandbox_description = "ZML Minecraft".into();
            cmd.stdin = SandboxStdio::Pipe;
            cmd.stdout = SandboxStdio::Pipe;
            cmd.stderr = SandboxStdio::Pipe;
            cmd.passthrough_environment = MINECRAFT_PASSTHROUGH_ENVIRONMENT
                .iter()
                .copied()
                .map(Into::into)
                .collect();
            #[cfg(target_os = "linux")]
            {
                cmd.extra_environment.insert("HOME".into(), "/tmp".into());
                cmd.extra_environment
                    .insert("XDG_DATA_HOME".into(), "/tmp".into());
                cmd.extra_environment
                    .insert("INSIDE_MODRINTH_SANDBOX".into(), "1".into());
                cmd.extra_environment
                    .insert("PATH".into(), "/usr/bin:/bin".into());
            }
            for arg in spec["args"].as_array().context("Missing args")? {
                cmd.args
                    .push(arg.as_str().context("Invalid arg")?.to_owned().into());
            }
            if let Some(vars) = spec["prime"].as_object() {
                for (k, v) in vars {
                    ensure!(
                        MINECRAFT_PASSTHROUGH_ENVIRONMENT.contains(&k.as_str()),
                        "Unexpected environment key"
                    );
                    cmd.extra_environment.insert(
                        k.clone().into(),
                        v.as_str().context("Invalid env")?.to_owned().into(),
                    );
                }
            }
            let mut child = s.rt.block_on(s.env.spawn(cmd))?;
            if let (Some(input), Some(output), Some(err)) =
                (child.stdin.take(), child.stdout.take(), child.stderr.take())
            {
                *pid = child.id().unwrap_or_default();
                *pipes = [transfer(input), transfer(output), transfer(err)];
                s.child = Some(child);
                Ok(())
            } else {
                let _ = s.rt.block_on(child.kill());
                anyhow::bail!("Missing sandbox pipes")
            }
        })(),
    )
}

#[unsafe(no_mangle)]
pub extern "C" fn zml_sb_poll(s: &mut Session, code: &mut i32) -> bool {
    let _guard = s.rt.enter();
    match s.child.as_mut().map(SandboxChild::try_wait) {
        Some(Ok(None)) => false,
        Some(Ok(Some(status))) => {
            *code = status.code().unwrap_or(-1);
            s.child = None;
            true
        }
        _ => {
            *code = -1;
            true
        }
    }
}
#[unsafe(no_mangle)]
pub extern "C" fn zml_sb_kill(s: &mut Session) {
    if let Some(c) = s.child.as_mut() {
        let _ = s.rt.block_on(c.kill());
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zml_sb_close(s: *mut Session) {
    if !s.is_null() {
        let mut session = unsafe { Box::from_raw(s) };
        zml_sb_kill(&mut session);
        if let Some(child) = session.child.as_mut() {
            let _ = session.rt.block_on(child.wait());
        }
        drop(session.api);
    }
}

#[cfg(all(test, target_os = "linux"))]
mod tests {
    use super::*;
    use std::{
        fs::{self, File},
        io::{Read, Write},
        os::fd::FromRawFd,
        ptr::null_mut,
    };
    extern "C" fn no_login(_: usize, _: *const u8, reply: *mut Reply) {
        unsafe { zml_sb_reply(reply, std::ptr::null()) }
    }
    #[test]
    fn login_is_bound_to_one_uuid() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        static CALLS: AtomicUsize = AtomicUsize::new(0);
        extern "C" fn count(_: usize, _: *const u8, reply: *mut Reply) {
            CALLS.fetch_add(1, Ordering::SeqCst);
            unsafe { zml_sb_reply(reply, std::ptr::null()) }
        }
        let uuid = Uuid::now_v7();
        let account = Account(uuid, 0, count);
        let (tx, rx) = tokio::sync::oneshot::channel();
        account.login(Uuid::now_v7(), tx);
        assert!(rx.blocking_recv().is_err());
        assert_eq!(CALLS.load(Ordering::SeqCst), 0);
        let (tx, rx) = tokio::sync::oneshot::channel();
        account.login(uuid, tx);
        assert!(rx.blocking_recv().is_err());
        assert_eq!(CALLS.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn sessions_have_independent_listeners() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let uuid = Uuid::now_v7();
            let service = || SandboxApiService::new(0, Arc::new(Account(uuid, 0, no_login)));
            let a = service().start_local(uuid).await.unwrap();
            let b = service().start_local(uuid).await.unwrap();
            assert_ne!(a.get_port(), b.get_port());
            assert!(a.get_dummy_access_token() != b.get_dummy_access_token());
            assert!(a.get_secret() != b.get_secret());
            let port = a.get_port();
            drop(a);
            for _ in 0..100 {
                if std::net::TcpListener::bind(("127.0.0.1", port)).is_ok() {
                    return;
                }
                tokio::time::sleep(std::time::Duration::from_millis(5)).await;
            }
            panic!("listener not released");
        });
    }

    // Explicit opt-in: requires a graphical Linux session, bwrap and xdg-dbus-proxy.
    #[test]
    #[ignore]
    fn boundary() {
        let root = PathBuf::from(std::env::var_os("ZML_BOUNDARY").unwrap())
            .canonicalize()
            .unwrap();
        let cwd = root.join("game");
        let java = PathBuf::from(std::env::var_os("ZML_JAVA").unwrap())
            .canonicalize()
            .unwrap();
        let agent = PathBuf::from(env!("ZML_AGENT_JAR"));
        for path in ["game/mods", "game/zml", "shared"] {
            fs::create_dir_all(root.join(path)).unwrap();
        }
        for path in ["private", "shared/data", "game/zml/metadata", "store"] {
            fs::write(root.join(path), "original").unwrap();
        }
        fs::hard_link(root.join("store"), cwd.join("mods/linked")).unwrap();
        let mut session = null_mut();
        let mut error = null_mut();
        let mut options = null_mut();
        let jar = CString::new(agent.to_str().unwrap()).unwrap();
        unsafe {
            // Random per-test service identifier; the callback cannot issue credentials.
            assert!(
                zml_sb_open(
                    Uuid::now_v7().as_bytes(),
                    0,
                    no_login,
                    jar.as_ptr(),
                    &mut session,
                    &mut options,
                    &mut error
                ),
                "{:?}",
                CStr::from_ptr(error)
            );
            let data: Value = serde_json::from_slice(CStr::from_ptr(options).to_bytes()).unwrap();
            zml_sb_free(options);
            let mut args = data["args"].as_array().unwrap().clone();
            args.extend([
                json!(format!("-javaagent:{}", agent.display())),
                json!("-cp"),
                json!(root.join("classes")),
            ]);
            let worker = std::env::var_os("ZML_WORKER").map(PathBuf::from);
            let game = [json!(root.join("private")), json!(root.join("shared/data"))];
            let mut packet = vec![42];
            let program = if let Some(exe) = &worker {
                let plan=json!({"java":java,"main":"Boundary","jvm":args,"game":[game[0],game[1],"jni"]}).to_string();
                packet = ((plan.len() + 5) as u32).to_le_bytes().to_vec();
                packet.push(1);
                packet.extend(plan.as_bytes());
                args = vec![json!("--jni-worker")];
                exe.clone()
            } else {
                args.push(json!("Boundary"));
                args.extend(game);
                java.join("bin/java")
            };
            let spec = CString::new(
                json!({"program":program,"cwd":cwd,
                "ro":[agent,java,root.join("shared"),root.join("classes")],
                "protect":[cwd.join("mods/linked"),cwd.join("zml")],"args":args})
                .to_string(),
            )
            .unwrap();
            let mut fds = [-1; 3];
            let mut pid = 0;
            assert!(
                zml_sb_spawn(&mut *session, spec.as_ptr(), &mut fds, &mut pid, &mut error),
                "{:?}",
                CStr::from_ptr(error)
            );
            let [mut input, mut output, mut err] = fds.map(|fd| File::from_raw_fd(fd as i32));
            input.write_all(&packet).unwrap();
            let mut output_bytes = Vec::new();
            let mut stderr = String::new();
            output.read_to_end(&mut output_bytes).unwrap();
            let stdout = String::from_utf8_lossy(&output_bytes);
            drop(input);
            err.read_to_string(&mut stderr).unwrap();
            let mut code = -1;
            while !zml_sb_poll(&mut *session, &mut code) {
                std::thread::sleep(std::time::Duration::from_millis(10));
            }
            zml_sb_close(session);
            assert_eq!(code, 0, "{stderr}");
            if worker.is_some() {
                assert!(
                    output_bytes.ends_with(&[9, 0, 0, 0, 4, 0, 0, 0, 0]),
                    "JNI exit packet"
                );
            }
            assert!(
                stdout.contains("boundary-ok")
                    && (stderr.contains("stderr-ok") || stdout.contains("stderr-ok"))
            );
            assert_eq!(fs::read(root.join("store")).unwrap(), b"original");
        }
    }
}
