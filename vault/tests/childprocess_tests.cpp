#include "../compute/childprocess.h"
#include <QTest>
#include "../pq/fhe/worker_channels.h"
#include <sys/stat.h>
#include <sys/wait.h>

class ChildProcessTests final : public QObject {
    Q_OBJECT
private slots:
    void forkedEndpoints() {
        for (bool single : {true, false}) {
            int incoming[2], outgoing[2];
            QVERIFY(pipe(incoming)==0);
            QVERIFY(pipe(outgoing)==0);
            const int marker = open("/dev/null", O_RDONLY);
            QVERIFY(marker > outgoing[1]);
            auto child = fork();
            QVERIFY(child >= 0);
            if (child == 0) {
                const int output = single ? incoming[0] : outgoing[1];
                if (!isolateWorkerChannels(incoming[0], output)) _exit(2);
                if (fcntl(incoming[0], F_GETFD) < 0 || fcntl(output, F_GETFD) < 0) _exit(3);
                for (int fd : {marker,incoming[1],outgoing[0]})
                    if (fcntl(fd,F_GETFD) >= 0 || errno != EBADF) _exit(4);
                struct stat info {};
                for (int stream = 0; stream < 3; ++stream)
                    if (fstat(stream,&info) || !S_ISCHR(info.st_mode)) _exit(5);
                _exit(0);
            }
            for (int fd : {incoming[0],incoming[1],outgoing[0],outgoing[1],marker}) close(fd);
            int status = 0;
            QCOMPARE(waitpid(child, &status, 0), child);
            QVERIFY(WIFEXITED(status));
            QCOMPARE(WEXITSTATUS(status), 0);
        }
    }

    void realChild() {
        qputenv("PROKYON_TEST_MARKER", "test-only");
        const int fd = fcntl(STDIN_FILENO, F_DUPFD, 100);
        QVERIFY(fd >= 100);
        QProcess child;
        Prokyon::prepareChild(child);
        child.start("/usr/bin/python3", {"-I", "-B", "-c",
            "import os, sys, errno, resource\n"
            "assert 'PROKYON_TEST_MARKER' not in os.environ\n"
            "assert resource.getrlimit(resource.RLIMIT_CORE)[0] == 0\n"
            "try: os.fstat(int(sys.argv[1]))\n"
            "except OSError as e: assert e.errno == errno.EBADF\n"
            "else: raise AssertionError('unexpected descriptor')",QString::number(fd)});
        const bool finished = child.waitForFinished(5000);
        close(fd);
        QVERIFY(finished);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(),0);
    }

    void minimalEnvironment() {
        qputenv("PROKYON_TEST_MARKER", "test-only");
        qputenv("SSH_AUTH_SOCK", "/tmp/example-socket");
        qputenv("XDG_RUNTIME_DIR", "/tmp/test-session");
        qputenv("DISPLAY", ":41");
        qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/tmp/test-bus");
        qputenv("LANG", "da_DK.UTF-8");
        qputenv("QT_IM_MODULES", "fixture");
        qputenv("HTTP_PROXY", "fixture");
        qputenv("NODE_EXTRA_CA_CERTS", "fixture");
        qputenv("GIT_SSL_CAINFO", "fixture");
        qputenv("PYTHONPATH", "fixture");
        qputenv("CUDA_VISIBLE_DEVICES", "");
        for (auto role : {Prokyon::Child::Cpu, Prokyon::Child::Ssh, Prokyon::Child::DesktopQuery, Prokyon::Child::Accelerator, Prokyon::Child::DesktopSession}) {
            QProcess p;
            Prokyon::prepareChild(p, role);
            const auto env = p.processEnvironment();
            QVERIFY(!env.contains("PROKYON_TEST_MARKER"));
            for (const auto key : {"HTTP_PROXY", "NODE_EXTRA_CA_CERTS", "GIT_SSL_CAINFO", "PYTHONPATH"})
                QVERIFY(!env.contains(key));
            const bool session = role == Prokyon::Child::DesktopSession;
            QCOMPARE(env.contains("SSH_AUTH_SOCK"), session || role == Prokyon::Child::Ssh);
            QCOMPARE(env.contains("XDG_RUNTIME_DIR"), session || role == Prokyon::Child::DesktopQuery);
            QCOMPARE(env.value("PATH"), QString("/usr/bin:/bin"));
            QCOMPARE(env.contains("DISPLAY"), session);
            QCOMPARE(env.contains("LANG"), session);
            QCOMPARE(env.contains("QT_IM_MODULES"), session);
            QCOMPARE(env.contains("DBUS_SESSION_BUS_ADDRESS"), session || role == Prokyon::Child::DesktopQuery);
            QVERIFY(p.unixProcessParameters().flags.testFlag(QProcess::UnixProcessFlag::DisableCoreDumps));
            QVERIFY(p.unixProcessParameters().flags.testFlag(QProcess::UnixProcessFlag::CloseFileDescriptors));
            if (role != Prokyon::Child::Accelerator) {
                QVERIFY(env.contains("CUDA_VISIBLE_DEVICES"));
                QVERIFY(env.value("CUDA_VISIBLE_DEVICES").isEmpty());
            }
        }
    }
};
QTEST_GUILESS_MAIN(ChildProcessTests)
#include "childprocess_tests.moc"
